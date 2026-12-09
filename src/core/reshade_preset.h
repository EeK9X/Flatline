// Flatline 1.44: ReShade preset import (HDR tab).
//
// Reads a ReShade preset (.ini) and copies the settings of two Auto HDR effects
// into Flatline's own HDR settings for the game:
//
// - AdvancedAutoHDR (Pumbo's AutoHDR, MIT, by Filippo Tarpini).
// - RenoFX HDR Toolkit (MIT, by Carlos Lopez / ShortFuse).
//
// An effect set up for an SDR game (SDR input) becomes "Make this game HDR"
// (peak, sRGB or gamma 2.2, bright-scene limiter); one set up for a game with
// its own HDR (scRGB or HDR10 input) becomes "Fix this game's HDR" (black floor,
// highlight fit and its peak, brightness). Settings Flatline has no match for
// are listed, so the user knows what was left out. The file is only read: no
// shader is compiled and nothing of ReShade is run.
//
// A preset file: lines of key=value, with [Effect.fx] sections. The lines before
// the first section are ReShade's own (Techniques=Name@File.fx,... lists the
// effects that are on).
#pragma once

#include "core/limiter_store.h"

#include <string>
#include <string_view>
#include <vector>

namespace spikebuster::core {

enum class PresetEffect { None, AdvancedAutoHdr, RenoFx };

struct PresetImport {
    PresetEffect effect = PresetEffect::None;
    bool effectOn = false;        // Listed in Techniques= (on in ReShade).
    bool hdrGame = false;         // Set up for a game with its own HDR.
    bool changes = false;         // Something to apply.

    // SDR to HDR (when !hdrGame).
    bool sdrHdr = false;
    int sdrHdrPeakNits = 0;
    bool setLimit = false;        // The effect has a bright-scene limiter of its own.
    bool sdrHdrLimit = true;
    bool sdrHdrSrgb = false;
    int sdrHdrHighlights = 1;     // 1.51: core::SdrHdrHighlights (an AutoHDR preset adds highlights).

    // Fixes for HDR games (when hdrGame).
    bool hdrFix = false;
    bool hdrBlackFloor = true;
    bool hdrTonemap = true;
    int hdrPeakNits = 0;
    int hdrBrightness = 100;
    int hdrGamePeakNits = 0;     // 1.50: the game's own peak (AdvancedAutoHDR's source peak); 0: not in the preset.

    std::vector<std::wstring> applied;   // "Brightest highlights: 600 nits"
    std::vector<std::wstring> skipped;   // Settings with no match in Flatline.
    std::wstring note;                   // Why nothing was imported, or a remark.
};

// `text`: the file's bytes (UTF-8 or ANSI; only ASCII keys are read).
PresetImport ImportReShadePreset(std::string_view text);

// Copies an import into a game's rule. Only the section it was set up for
// changes (SDR to HDR, or the fixes for HDR games).
void ApplyPresetImport(const PresetImport& import, GameRule& rule);

// The effect's name for messages.
const wchar_t* PresetEffectName(PresetEffect effect);

} // namespace spikebuster::core
