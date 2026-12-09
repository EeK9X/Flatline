#include "check.h"

#include "core/reshade_preset.h"

using namespace spikebuster::core;

namespace {
bool Has(const std::vector<std::wstring>& list, const std::wstring& part) {
    for (const auto& s : list)
        if (s.find(part) != std::wstring::npos) return true;
    return false;
}
}

TEST(PresetWithoutAutoHdrEffectsImportsNothing) {
    const auto r = ImportReShadePreset("Techniques=SMAA@SMAA.fx\n[SMAA.fx]\nEdgeDetectionThreshold=0.1\n");
    CHECK(r.effect == PresetEffect::None);
    CHECK(!r.changes);
    CHECK(!r.note.empty());
    CHECK(!ImportReShadePreset("").changes);
}

TEST(PumboSdrPresetMakesTheGameHdr) {
    const auto r = ImportReShadePreset(
        "\xEF\xBB\xBF" "PreprocessorDefinitions=\r\n"
        "Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx,SMAA@SMAA.fx\r\n"
        "TechniqueSorting=SMAA@SMAA.fx,AdvancedAutoHDR@AdvancedAutoHDR.fx\r\n\r\n"
        "[AdvancedAutoHDR.fx]\r\nAUTO_HDR_MAX_NITS=650.000000\r\nAUTO_HDR_METHOD=1\r\nIN_COLOR_SPACE=1\r\n"
        "OUTPUT_WHITE_LEVEL_NITS=203.000000\r\nSHADOW_TUNING=1.000000\r\nHIGHLIGHT_SATURATION=1.100000\r\n");
    CHECK(r.effect == PresetEffect::AdvancedAutoHdr);
    CHECK(r.effectOn);
    CHECK(r.changes && !r.hdrGame);
    CHECK(r.sdrHdr);
    CHECK(r.sdrHdrPeakNits == 650);
    CHECK(r.sdrHdrSrgb);
    CHECK(!r.setLimit);
    // Changed from their defaults with no match: listed. Left at defaults: not.
    CHECK(Has(r.skipped, L"Output paper white"));
    CHECK(Has(r.skipped, L"Highlight saturation"));
    CHECK(!Has(r.skipped, L"Shadow"));
    CHECK(Has(r.applied, L"650 nits"));

    GameRule rule;
    rule.sdrHdrLimit = false;
    ApplyPresetImport(r, rule);
    CHECK(rule.sdrHdr && rule.sdrHdrPeakNits == 650 && rule.sdrHdrSrgb);
    CHECK(!rule.sdrHdrLimit);    // AdvancedAutoHDR has no limiter: Flatline's is kept.
    CHECK(!rule.hdrFix);
}

TEST(PumboWithoutAutoHdrMethodChangesNothing) {
    const auto r = ImportReShadePreset("Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\n[AdvancedAutoHDR.fx]\nAUTO_HDR_MAX_NITS=800\n");
    CHECK(r.effect == PresetEffect::AdvancedAutoHdr);
    CHECK(!r.changes);
    CHECK(r.note.find(L"None") != std::wstring::npos);
    GameRule rule;
    ApplyPresetImport(r, rule);
    CHECK(!rule.sdrHdr);
}

TEST(PumboHdrPresetSetsTheHdrFixes) {
    const auto r = ImportReShadePreset(
        "Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\n[AdvancedAutoHDR.fx]\nIN_COLOR_SPACE=5\nFIX_SRGB_2_2_GAMMA_MISMATCH_TYPE=1\n"
        "HDR_TONEMAP=1\nHDR_PEAK_WHITE=1000.000000\nSOURCE_HDR_WHITE_LEVEL_NITS=200\nOUTPUT_WHITE_LEVEL_NITS=250\n");
    CHECK(r.changes && r.hdrGame);
    CHECK(r.hdrFix && r.hdrBlackFloor && r.hdrTonemap);
    CHECK(r.hdrPeakNits == 1000);
    CHECK(r.hdrBrightness == 125);
    GameRule rule;
    ApplyPresetImport(r, rule);
    CHECK(rule.hdrFix && rule.hdrBlackFloor && rule.hdrTonemap && rule.hdrPeakNits == 1000 && rule.hdrBrightness == 125);
    CHECK(!rule.sdrHdr);
}

TEST(RenoFxBoostMakesTheGameHdrWithItsLimiter) {
    const auto r = ImportReShadePreset(
        "Techniques=RenoFX@RenoFXHDRToolkit.fx\n[RenoFXHDRToolkit.fx]\nINPUT_TRANSFER=3\nHDR_BOOST=4.0\nGAME_BRIGHTNESS_NITS=200\n"
        "TONEMAP_PEAK_NITS=700\nHDR_BOOST_APL_LIMITER=0\nSATURATION=60\n");
    CHECK(r.effect == PresetEffect::RenoFx);
    CHECK(r.changes && !r.hdrGame && r.sdrHdr);
    CHECK(r.sdrHdrPeakNits == 700);   // 4 x 200 nits, under the tone mapper's 700.
    CHECK(!r.sdrHdrSrgb);
    CHECK(r.setLimit && !r.sdrHdrLimit);
    CHECK(Has(r.skipped, L"Saturation"));
    GameRule rule;
    ApplyPresetImport(r, rule);
    CHECK(rule.sdrHdr && rule.sdrHdrPeakNits == 700 && !rule.sdrHdrLimit);
}

TEST(RenoFxSrgbWithoutGammaEmulationDecodesSrgb) {
    const auto r = ImportReShadePreset("Techniques=RenoFX@RenoFXHDRToolkit.fx\n[RenoFXHDRToolkit.fx]\nINPUT_TRANSFER=2\nHDR_BOOST=3\nGAMMA_CORRECTION=0\n");
    CHECK(r.sdrHdr && r.sdrHdrSrgb);
    CHECK(r.sdrHdrPeakNits == 300);
}

TEST(RenoFxHdrInputSetsTheHdrFixes) {
    const auto r = ImportReShadePreset("Techniques=RenoFX@RenoFXHDRToolkit.fx\n[RenoFXHDRToolkit.fx]\nINPUT_TRANSFER=5\nTONEMAP_PEAK_NITS=900\n"
                                       "GAME_BRIGHTNESS_NITS=150\nINPUT_SCALING_NITS=100\n");
    CHECK(r.changes && r.hdrGame);
    CHECK(r.hdrFix && r.hdrBlackFloor && r.hdrTonemap);   // RenoFX defaults: gamma 2.2 emulation and tone mapper on.
    CHECK(r.hdrPeakNits == 900);
    CHECK(r.hdrBrightness == 150);
}

TEST(PresetPrefersTheEffectThatIsOn) {
    const auto r = ImportReShadePreset(
        "Techniques=RenoFX@RenoFXHDRToolkit.fx\n[AdvancedAutoHDR.fx]\nAUTO_HDR_METHOD=1\n[RenoFXHDRToolkit.fx]\nHDR_BOOST=2\nINPUT_TRANSFER=3\n");
    CHECK(r.effect == PresetEffect::RenoFx);
    CHECK(r.effectOn);
    CHECK(r.note.find(L"AdvancedAutoHDR") != std::wstring::npos);
    // An effect that is off still gives its saved settings, with a note.
    const auto off = ImportReShadePreset("Techniques=SMAA@SMAA.fx\n[AdvancedAutoHDR.fx]\nAUTO_HDR_METHOD=1\n");
    CHECK(off.changes && !off.effectOn);
    CHECK(off.note.find(L"off") != std::wstring::npos);
}

// 1.50: AdvancedAutoHDR's "Input HDR peak white level" is the game's own peak.
TEST(PumboSourcePeakBecomesTheGamesPeak) {
    const auto r = ImportReShadePreset(
        "Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\n[AdvancedAutoHDR.fx]\nIN_COLOR_SPACE=4\nHDR_TONEMAP=1\nHDR_PEAK_WHITE=800\n"
        "HDR_SOURCE_PEAK_WHITE=4000\n");
    CHECK(r.hdrGame && r.hdrGamePeakNits == 4000);
    CHECK(Has(r.applied, L"Game's peak brightness: 4000 nits"));
    CHECK(!Has(r.skipped, L"Source peak"));
    GameRule rule;
    ApplyPresetImport(r, rule);
    CHECK(rule.hdrGamePeakNits == 4000);
    // 0 (Pumbo's "ignore") leaves the game's setting alone.
    const auto none = ImportReShadePreset(
        "Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\n[AdvancedAutoHDR.fx]\nIN_COLOR_SPACE=4\nHDR_TONEMAP=1\nHDR_SOURCE_PEAK_WHITE=0\n");
    CHECK(none.hdrGamePeakNits == 0);
    GameRule kept;
    kept.hdrGamePeakNits = 1000;
    ApplyPresetImport(none, kept);
    CHECK(kept.hdrGamePeakNits == 1000);
}

TEST(PumboColorMethodsBecomeBrightColors) {
    const auto luma = ImportReShadePreset("Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\n[AdvancedAutoHDR.fx]\nAUTO_HDR_METHOD=1\n");
    CHECK(luma.sdrHdrHighlights == 1);
    CHECK(Has(luma.applied, L"Highlights: Brighter highlights"));
    const auto blend = ImportReShadePreset("Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\n[AdvancedAutoHDR.fx]\nAUTO_HDR_METHOD=6\n");
    CHECK(blend.sdrHdrHighlights == 2);
    CHECK(Has(blend.applied, L"Highlights: Brighter highlights and colors"));
    GameRule rule;
    ApplyPresetImport(blend, rule);
    CHECK(rule.sdrHdr && rule.sdrHdrHighlights == 2);
}
