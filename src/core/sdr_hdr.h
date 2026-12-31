// Flatline 1.43: SDR to HDR. The math behind the shader in pacer/sdr_hdr.cpp,
// in plain C++ so it can be tested (tests/sdr_hdr_tests.cpp).
//
// An SDR game's frame is decoded to linear light (gamma 2.2, or the sRGB curve),
// put at Windows' SDR content brightness (paper white), and its brightest parts
// are stretched toward a chosen peak:
//
//   out = y * paper + amount * (peak - paper) * t^2.5,  t = (y - knee) / (1 - knee)
//
// for a brightness y above the knee (0.5, linear), so white (1.0) lands on the
// peak and everything below the knee keeps its SDR brightness. Color is scaled
// with y, which keeps hue. 1.51: the curve's shape (2.5) and the "Bright colors"
// brightness are PumboAutoHDR's (Filippo Tarpini, MIT; the blend by MaxG3D).
//
// 1.51 Highlights choice:
// - Off: the SDR picture at paper white with gamma 2.2, no extra brightness:
//   fixes the washed-out look Windows gives SDR games in HDR (its sRGB curve).
// - Normal: y is the luminance.
// - Bright colors: y leans toward the brightest channel (2/3 luminance, 1/3
//   max), so bright reds and blues, which have little luminance, glow too.
//
// The bright-scene limiter (on by default) keeps the average of the whole screen
// under a budget (the display's full-screen brightness): `amount` drops from 1
// toward 0 in bright scenes, quickly when a scene gets brighter and slowly when
// it gets darker, so an OLED doesn't dim the picture and static HUDs aren't
// pushed to full brightness on bright screens.
#pragma once

#include "core/pacer_protocol.h"

namespace spikebuster::core {

constexpr int kSdrHdrDefaultPeakNits = 500;
constexpr int kSdrHdrMinPeakNits = 200;
constexpr double kSdrHdrKnee = 0.5;
constexpr double kSdrHdrShoulderPow = 2.5;

enum class SdrHdrHighlights : int { Off = 0, Normal = 1, BrightColors = 2 };

// The brightness the curve works on, for linear rgb 0..1.
double SdrHdrBrightness(const double rgb[3], SdrHdrHighlights highlights);

// Gamma 2.2 (default) or the sRGB curve, for one channel value 0..1.
double SdrDecode(double v, bool srgb);

// Output luminance in nits for linear SDR luminance `y` (0..1).
double SdrHdrExpand(double y, double paperNits, double peakNits, double amount);

// 2.19: the Colors slider, in percent. 100 leaves colors as the game drew them; more moves them away from gray and past
// what SDR can show, up to BT.2020. `rgb` is linear BT.709 (scRGB: a color outside it has a negative channel). Brightness
// and grays stay, and no channel goes above `limit` that wasn't already.
constexpr int kSdrHdrColorsDefault = 100, kSdrHdrColorsMax = 200;
void SdrHdrColors(double rgb[3], int percent, double limit);

// The limiter: how much of the stretch a scene gets (0..1). `meanBase` is the
// scene's average at paper white, `meanExtra` the average the full stretch
// adds (both in nits), `budgetNits` the limit (0: no limit).
double SdrHdrSceneAmount(double meanBase, double meanExtra, double budgetNits);

// One frame's step from `previous` toward `target`.
double SdrHdrSmooth(double previous, double target);

// The limiter's budget: the display's full-screen brightness when Windows knows
// it, otherwise 40% of the peak, never below paper white. 0 with the limiter off.
double SdrHdrBudgetNits(bool limit, double fullFrameNits, double paperNits, double peakNits);

// The peak the slider allows: 200 nits up to the display's peak.
int SdrHdrPeakFor(int chosenNits, int displayPeakNits);

// The graphics APIs (MotionApi, 0: no frame yet) SDR to HDR works in. Vulkan (2.21) and DirectX 10 (2.21) only where
// Flatline joins a game at its start, which the Experimental build does.
constexpr bool SdrHdrWorksIn(uint32_t api, bool joinsAtStart) {
    return api == kMotionApiNone || api == kMotionApiD3D11 || api == kMotionApiD3D12 || (joinsAtStart && (api == kMotionApiVulkan || api == kMotionApiD3D10));
}

} // namespace spikebuster::core
