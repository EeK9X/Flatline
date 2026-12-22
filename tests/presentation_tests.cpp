#include "check.h"

#include "core/presentation.h"

using namespace spikebuster::core;

namespace {

// Exact strings produced by the ETW collector (src/app/presentation_etw.cpp).
const std::wstring kIndependentFlip = L"Hardware: Independent Flip";
const std::wstring kHcif = L"Hardware Composed: Independent Flip";
const std::wstring kLegacyFlip = L"Hardware: Legacy Flip";
const std::wstring kComposedFlip = L"Composed: Flip";
const std::wstring kLegacyCopy = L"Hardware: Legacy Copy to front buffer";
const std::wstring kGpuGdi = L"Composed: Copy with GPU GDI";
const std::wstring kCpuGdi = L"Composed: Copy with CPU GDI";

} // namespace

TEST(GradeForEveryCollectorModel) {
    CHECK(GradePresentation(kIndependentFlip, false) == PresentationGrade::Best);
    CHECK(GradePresentation(kHcif, false) == PresentationGrade::Best);
    CHECK(GradePresentation(kComposedFlip, false) == PresentationGrade::Good);
    CHECK(GradePresentation(kLegacyCopy, false) == PresentationGrade::Good);
    CHECK(GradePresentation(kGpuGdi, false) == PresentationGrade::Poor);
    CHECK(GradePresentation(kCpuGdi, false) == PresentationGrade::Poor);
}

TEST(GradeIsUnavailableForEmptyOrUnknownModel) {
    CHECK(GradePresentation(L"", false) == PresentationGrade::Unavailable);
    CHECK(GradePresentation(L"", true) == PresentationGrade::Unavailable);
    CHECK(GradePresentation(L"Something new", false) == PresentationGrade::Unavailable);
}

TEST(GradeIgnoresCase) {
    CHECK(GradePresentation(L"HARDWARE: INDEPENDENT FLIP", false) == PresentationGrade::Best);
    CHECK(GradePresentation(L"composed flip", false) == PresentationGrade::Good);
}

TEST(LegacyFlipDependsOnExclusiveFullscreenContext) {
    CHECK(GradePresentation(kLegacyFlip, true) == PresentationGrade::Best);
    CHECK(GradePresentation(kLegacyFlip, false) == PresentationGrade::Good);
    CHECK_EQ(PresentationContextShort(kLegacyFlip, true), std::wstring(L"likely FSE"));
    CHECK_EQ(PresentationContextShort(kLegacyFlip, false), std::wstring(L"FSE unconfirmed"));
    CHECK_EQ(PresentationModelDisplay(kLegacyFlip, true), kLegacyFlip + L" — likely exclusive fullscreen confirmed");
    CHECK_EQ(PresentationModelDisplay(kLegacyFlip, false), kLegacyFlip + L" — exclusive fullscreen not confirmed");
}

TEST(ModelDisplayLeavesOtherModelsUnchanged) {
    CHECK_EQ(PresentationModelDisplay(L"", false), std::wstring(L"Unavailable"));
    CHECK_EQ(PresentationModelDisplay(kIndependentFlip, true), kIndependentFlip);
}

TEST(GradeNames) {
    CHECK_EQ(std::wstring(PresentationGradeName(PresentationGrade::Best)), std::wstring(L"BEST"));
    CHECK_EQ(std::wstring(PresentationGradeName(PresentationGrade::Good)), std::wstring(L"GOOD"));
    CHECK_EQ(std::wstring(PresentationGradeName(PresentationGrade::Poor)), std::wstring(L"POOR"));
    CHECK_EQ(std::wstring(PresentationGradeName(PresentationGrade::Unavailable)), std::wstring(L"UNAVAILABLE"));
}

TEST(ShortModelNames) {
    CHECK_EQ(ShortPresentationModel(kHcif), std::wstring(L"HCIF"));
    CHECK_EQ(ShortPresentationModel(kIndependentFlip), std::wstring(L"Independent Flip"));
    CHECK_EQ(ShortPresentationModel(kLegacyFlip), std::wstring(L"Legacy Flip"));
    CHECK_EQ(ShortPresentationModel(kComposedFlip), std::wstring(L"Composed Flip"));
    CHECK_EQ(ShortPresentationModel(kLegacyCopy), std::wstring(L"Legacy Copy"));
    CHECK_EQ(ShortPresentationModel(kGpuGdi), std::wstring(L"GDI Copy"));
    CHECK_EQ(ShortPresentationModel(L""), std::wstring(L"Unknown model"));
    CHECK_EQ(ShortPresentationModel(L"Mystery"), std::wstring(L"Mystery"));
}

TEST(ReferenceTableRows) {
    CHECK_EQ(PresentationReferenceIndex(kIndependentFlip), 0);
    CHECK_EQ(PresentationReferenceIndex(kHcif), 1);
    CHECK_EQ(PresentationReferenceIndex(kLegacyFlip), 2);
    CHECK_EQ(PresentationReferenceIndex(kComposedFlip), 3);
    CHECK_EQ(PresentationReferenceIndex(kLegacyCopy), 4);
    CHECK_EQ(PresentationReferenceIndex(kCpuGdi), 5);
    CHECK_EQ(PresentationReferenceIndex(L""), -1);
}

TEST(ContextForEachModel) {
    CHECK_EQ(PresentationContextShort(kHcif, false), std::wstring(L"hardware overlay plane"));
    CHECK_EQ(PresentationContextShort(kIndependentFlip, false), std::wstring(L"direct flip"));
    CHECK_EQ(PresentationContextShort(kComposedFlip, false), std::wstring(L"DWM composed"));
    CHECK_EQ(PresentationContextShort(kLegacyCopy, false), std::wstring(L"front-buffer copy"));
    CHECK_EQ(PresentationContextShort(kGpuGdi, false), std::wstring(L"legacy copy"));
    CHECK_EQ(PresentationContextShort(L"", false), std::wstring());
}

TEST(HeadingWaitsWithoutModel) {
    PresentationInfo info;
    info.valid = true;
    CHECK_EQ(PresentationHeading(info), std::wstring(L"WAITING FOR PRESENTATION TELEMETRY"));
    info.presentationModel = kIndependentFlip;
    CHECK_EQ(PresentationHeading(info), std::wstring(L"BEST — Independent Flip · direct flip"));
}

TEST(SummaryCoversStates) {
    PresentationInfo info;
    CHECK(PresentationSummary(info).find(L"Start a game") == 0);
    info.valid = true;
    CHECK(PresentationSummary(info).find(L"Waiting for Windows") != std::wstring::npos);
    info.presentationModel = kLegacyFlip;
    CHECK(PresentationSummary(info).find(L"can't confirm") != std::wstring::npos);
    info.likelyExclusive = true;
    CHECK(PresentationSummary(info).find(L"exclusive fullscreen, so frames go straight") != std::wstring::npos);
    info.presentationModel = L"Mystery";
    CHECK(PresentationSummary(info).find(L"can't grade yet") != std::wstring::npos);
}

TEST(MpoOffSettingFindsBothRegistrySettings) {
    CHECK_EQ(MpoOffSetting(std::nullopt, std::nullopt), std::wstring());
    CHECK_EQ(MpoOffSetting(1, std::nullopt), std::wstring(L"DisableOverlays"));   // Missed before 1.87.
    CHECK_EQ(MpoOffSetting(std::nullopt, 5), std::wstring(L"OverlayTestMode"));
    CHECK_EQ(MpoOffSetting(1, 5), std::wstring(L"DisableOverlays and OverlayTestMode"));
    CHECK_EQ(MpoOffSetting(0, 0), std::wstring());
    CHECK_EQ(MpoOffSetting(std::nullopt, 1), std::wstring());

    CHECK_EQ(MpoPolicyText(L"", false), std::wstring(L"Driver controlled"));
    CHECK_EQ(MpoPolicyText(L"DisableOverlays", false), std::wstring(L"Off in the registry (DisableOverlays)"));
    CHECK_EQ(MpoPolicyText(L"OverlayTestMode", true), std::wstring(L"On (Windows ignores OverlayTestMode)"));
}

TEST(SummaryNamesTheMpoSettingOnlyWhenFramesAreCopied) {
    PresentationInfo info;
    info.valid = true;
    info.presentationModel = kComposedFlip;
    CHECK(PresentationSummary(info).find(L"registry") == std::wstring::npos);
    info.mpoOffSetting = L"DisableOverlays";
    CHECK(PresentationSummary(info).find(L"DisableOverlays in HKLM") != std::wstring::npos);
    CHECK(PresentationSummary(info).find(L"OverlayTestMode") == std::wstring::npos);
    info.presentationModel = kIndependentFlip;   // Already the best path: nothing to fix.
    CHECK(PresentationSummary(info).find(L"registry") == std::wstring::npos);
}

TEST(PathTextFormatting) {
    PresentationInfo info;
    info.valid = true;
    info.collector = L"ETW";
    CHECK_EQ(PresentationPathText(info),
        std::wstring(L"PATH     UNAVAILABLE — awaiting presentation model · MPO ? · ETW"));

    info.presentationModel = kHcif;
    info.mpoReported = true;
    info.mpoActive = true;
    info.presentRuntime = L"DXGI";
    CHECK_EQ(PresentationPathText(info),
        std::wstring(L"PATH     BEST — HCIF · hardware overlay plane · MPO ON · DXGI · ETW"));

    info.presentationModel = kComposedFlip;
    info.mpoActive = false;
    info.mpoOffSetting = L"OverlayTestMode";
    info.presentRuntime.clear();
    info.collector = L"ETW denied";
    CHECK_EQ(PresentationPathText(info),
        std::wstring(L"PATH     GOOD — Composed Flip · DWM composed · MPO OFF · MPO POLICY OFF · ETW denied"));
}

TEST(MulDivRoundMatchesWin32MulDiv) {
    CHECK_EQ(MulDivRound(3840, 67, 100), 2573);   // 2572.8 rounds up
    CHECK_EQ(MulDivRound(2560, 50, 100), 1280);
    CHECK_EQ(MulDivRound(5, 1, 2), 3);            // .5 rounds away from zero
    CHECK_EQ(MulDivRound(-5, 1, 2), -3);
    CHECK_EQ(MulDivRound(1, 1, 0), -1);
    CHECK_EQ(MulDivRound(2147483647, 2, 1), -1);  // overflow
}

TEST(KnownScaleDerivesRenderDimensions) {
    CHECK_EQ(DeriveScaledDimension(3840, 50), 1920);
    CHECK_EQ(DeriveScaledDimension(2160, 67), 1447);  // 1447.2
    CHECK_EQ(DeriveScaledDimension(3840, 100), 3840);
    CHECK_EQ(DeriveScaledDimension(1, 1), 1);         // never below 1
    CHECK_EQ(DeriveScaledDimension(100, 0), 1);
}

TEST(GraphicsApiFromRuntimeAndModules) {
    const std::wstring dxgi = L"DXGI";
    CHECK_EQ(GraphicsApiLabel({L"C:\\Windows\\System32\\d3d11.dll", L"C:\\Windows\\System32\\d3d12.dll"}, dxgi), std::wstring(L"DX12"));
    CHECK_EQ(GraphicsApiLabel({L"d3d11.dll"}, dxgi), std::wstring(L"DX11"));
    CHECK_EQ(GraphicsApiLabel({L"d3d9.dll"}, L"Direct3D 9"), std::wstring(L"DX9"));
    CHECK_EQ(GraphicsApiLabel({L"d3d8.dll", L"d3d9.dll"}, L"Direct3D 9"), std::wstring(L"DX8"));
    CHECK_EQ(GraphicsApiLabel({L"vulkan-1.dll", L"d3d11.dll"}, L"Other"), std::wstring(L"Vulkan"));
    CHECK_EQ(GraphicsApiLabel({L"opengl32.dll"}, L"Other"), std::wstring(L"OpenGL"));
    CHECK_EQ(GraphicsApiLabel({}, dxgi), std::wstring(L"DXGI"));
    CHECK(GraphicsApiLabel({}, L"").empty());
}

TEST(GraphicsApiVulkanThroughDxgiOnNvidia) {
    // NVIDIA's "Layered on DXGI swapchain": a Vulkan game loads Direct3D 12 and PresentMon says DXGI.
    const std::wstring win = L"C:\\Windows";
    const std::vector<std::wstring> layered{L"D:\\Games\\Conker\\conker.exe", L"C:\\Windows\\System32\\vulkan-1.dll",
                                            L"C:\\Windows\\System32\\DriverStore\\FileRepository\\nv\\nvoglv64.dll",
                                            L"C:\\Windows\\System32\\dxgi.dll", L"C:\\Windows\\System32\\d3d12.dll",
                                            L"C:\\Windows\\System32\\D3D12Core.dll", L"C:\\Windows\\System32\\d3d11.dll"};
    CHECK_EQ(GraphicsApiLabel(layered, L"DXGI", 0, win), std::wstring(L"Vulkan"));
    CHECK_EQ(GraphicsApiLabel(layered, L"", 0, win), std::wstring(L"Vulkan"));
    CHECK_EQ(GraphicsApiLabel(layered, L"Other", 0, win), std::wstring(L"Vulkan"));
    // OpenGL the same way.
    CHECK_EQ(GraphicsApiLabel({L"C:\\Windows\\System32\\opengl32.dll", L"C:\\Windows\\System32\\nvoglv64.dll", L"C:\\Windows\\System32\\d3d12.dll"},
                              L"DXGI", 0, win), std::wstring(L"OpenGL"));
    CHECK_EQ(GraphicsApiLabel({L"opengl32.dll", L"ig9icd64.dll", L"d3d11.dll"}, L"DXGI"), std::wstring(L"OpenGL"));
    // A DirectX 12 game that only links Vulkan or OpenGL (no driver loaded for them) stays DX12.
    CHECK_EQ(GraphicsApiLabel({L"vulkan-1.dll", L"opengl32.dll", L"d3d12.dll", L"D3D12Core.dll", L"d3d11.dll"}, L"DXGI"), std::wstring(L"DX12"));
    // A Direct3D 11 game that links d3d12.dll without making a device: DX11.
    CHECK_EQ(GraphicsApiLabel({L"d3d11.dll", L"d3d12.dll"}, L"DXGI"), std::wstring(L"DX12"));   // No sign either way: as before.
    CHECK_EQ(GraphicsApiLabel({L"d3d11.dll"}, L"DXGI"), std::wstring(L"DX11"));
    CHECK_EQ(GraphicsApiLabel({L"amdvlk64.dll", L"vulkan-1.dll", L"d3d12.dll"}, L"DXGI"), std::wstring(L"Vulkan"));
}

TEST(GraphicsApiFromInsideTheGame) {
    // Flatline's limiter DLL saw the game's own present: that wins over the DLLs.
    const std::vector<std::wstring> both{L"vulkan-1.dll", L"nvoglv64.dll", L"d3d12.dll", L"D3D12Core.dll"};
    CHECK_EQ(GraphicsApiLabel(both, L"DXGI", 20), std::wstring(L"Vulkan"));
    CHECK_EQ(GraphicsApiLabel(both, L"DXGI", 12), std::wstring(L"DX12"));
    CHECK_EQ(GraphicsApiLabel({L"d3d11.dll", L"d3d12.dll"}, L"DXGI", 11), std::wstring(L"DX11"));
    CHECK_EQ(GraphicsApiLabel({L"d3d10.dll"}, L"DXGI", 10), std::wstring(L"DX10"));
    CHECK_EQ(GraphicsApiLabel({L"d3d9.dll"}, L"", 9), std::wstring(L"DX9"));
    CHECK_EQ(GraphicsApiLabel({L"d3d8.dll", L"d3d9.dll"}, L"", 9), std::wstring(L"DX8"));
    CHECK_EQ(GraphicsApiLabel({L"opengl32.dll", L"nvoglv64.dll", L"d3d12.dll"}, L"DXGI", 30), std::wstring(L"OpenGL"));
    CHECK_EQ(GraphicsApiLabel({}, L"", 20), std::wstring(L"Vulkan"));   // Modules unreadable: still known.
}

TEST(GraphicsApiDxvk) {
    const std::wstring win = L"C:\\Windows";
    const std::vector<std::wstring> dxvk11{L"D:\\Games\\Old\\game.exe", L"D:\\Games\\Old\\d3d11.dll", L"D:\\Games\\Old\\dxgi.dll",
                                           L"C:\\Windows\\System32\\vulkan-1.dll", L"C:\\Windows\\System32\\nvoglv64.dll"};
    CHECK_EQ(GraphicsApiLabel(dxvk11, L"DXGI", 0, win), std::wstring(L"DX11 (DXVK)"));
    CHECK_EQ(GraphicsApiLabel(dxvk11, L"Other", 0, win), std::wstring(L"DX11 (DXVK)"));
    CHECK_EQ(GraphicsApiLabel(dxvk11, L"DXGI", 11, win), std::wstring(L"DX11 (DXVK)"));
    const std::vector<std::wstring> dxvk9{L"D:\\Games\\Old\\d3d9.dll", L"C:\\Windows\\System32\\vulkan-1.dll", L"C:\\Windows\\SysWOW64\\nvoglv32.dll"};
    CHECK_EQ(GraphicsApiLabel(dxvk9, L"Other", 0, win), std::wstring(L"DX9 (DXVK)"));
    CHECK_EQ(GraphicsApiLabel(dxvk9, L"Other", 9, win), std::wstring(L"DX9 (DXVK)"));
    // d3d8to9 on Windows' Direct3D 9.
    CHECK_EQ(GraphicsApiLabel({L"D:\\Games\\Old\\d3d8.dll", L"C:\\Windows\\SysWOW64\\d3d9.dll"}, L"Direct3D 9", 0, win), std::wstring(L"DX8"));
    CHECK_EQ(GraphicsApiLabel({L"D:\\Games\\Old\\d3d8.dll", L"C:\\Windows\\SysWOW64\\d3d9.dll"}, L"", 9, win), std::wstring(L"DX8"));
    // Windows' own DLLs aren't wrappers, in any case.
    CHECK_EQ(GraphicsApiLabel({L"c:\\windows\\system32\\D3D11.dll", L"C:\\Windows\\System32\\vulkan-1.dll"}, L"DXGI", 0, win), std::wstring(L"DX11"));
}
