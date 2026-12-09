// Flatline core: fixes for games with their own HDR (1.42).
//
// Three changes to the game's finished HDR picture, made in FlatlinePacer.dll's
// shader (motion_shader.h, motion.frag) on the way to the display. This file
// holds the same math in C++ for tests and the values the shader gets.
//
// - Black floor: many HDR games encode their dark tones with the sRGB curve,
//   while the SDR picture they are graded against was seen on gamma 2.2
//   displays. On an OLED that lifts blacks to gray. Below the reference white,
//   each channel is re-shaped from the sRGB curve to gamma 2.2 (the "gamma 2.2
//   fix" of the HDR Gaming Database). Above it nothing changes.
// - Brightness: the whole picture times a factor (50% to 200%).
// - Highlights: the ITU-R BT.2390 EETF (written from the standard) fits the
//   game's highlights under the display's peak. It works on the brightest
//   channel (measured in BT.2020, the display's own container, where displays
//   clip) and scales the others with it, so colors keep their hue.
//   1.50: the curve starts from the game's own peak (the value in its HDR menu,
//   times the brightness), not from 10,000 nits, and does nothing when that
//   already fits the display. A game set to the display's peak is left as it
//   is (the passive "HGiG" way Filippo Tarpini's Luma and PumboAutoHDR take).
//
// Units: nits, linear light.
#pragma once

namespace spikebuster::core {

// Per game, from the HDR tab.
struct HdrFixSettings {
    bool on = false;
    bool blackFloor = true;
    bool tonemap = true;
    int peakNits = 0;          // 0: the display's peak.
    int brightnessPct = 100;   // 50 to 200.
    int gamePeakNits = 0;      // 1.50: the peak set in the game's HDR menu; 0: the game has none (10,000).
};

// 1.50: the black floor's reference white for games with their own HDR: the
// HDR standard's graphics white (ITU-R BT.2408), as Luma and PumboAutoHDR use.
constexpr double kHdrReferenceWhiteNits = 203;
// The brightest a game can send (PQ's top).
constexpr double kHdrMaxNits = 10000;

// What the shader gets.
struct HdrFixParams {
    bool on = false;
    bool blackFloor = false;
    double whiteNits = kHdrReferenceWhiteNits;   // Black floor reference white.
    double gain = 1.0;         // Brightness.
    double targetNits = 0;     // Highlights fitted under this; 0: no fitting (also when the game already fits).
    double sourceNits = kHdrMaxNits;   // The brightest the game sends after the brightness (game peak x gain).
};

// `displayPeakNits`: from Windows (0: unknown, no fitting).
HdrFixParams MakeHdrFixParams(const HdrFixSettings& settings, double displayPeakNits);

// 1.50: the curve's source for a game peak (0: none, 10,000) and a brightness
// gain, and whether a game with that source needs fitting under `targetNits`.
double HdrFixSourceNits(int gamePeakNits, double gain);
bool HdrFixNeedsFit(double sourceNits, double targetNits);

// SMPTE ST 2084 (PQ): nits <-> signal 0..1.
double PqFromNits(double nits);
double NitsFromPq(double signal);

// The sRGB encoding curve (IEC 61966-2-1), linear 0..1 -> signal 0..1.
double SrgbEncode(double linear);

// BT.2390 EETF: `nits` from a source mastered up to `sourceNits`, for a display
// whose peak is `targetNits` (black 0). Unchanged when the target is at or above the source.
double Bt2390(double nits, double targetNits, double sourceNits);

// The brightest channel of a color in BT.2020 primaries. `scrgb`: the color is
// in scRGB's BT.709 primaries (it is converted); else it is BT.2020 already (HDR10).
double MaxChannelBt2020(const double rgb[3], bool scrgb);

// The whole fix on one pixel (rgb in nits), as the shader does it. `scrgb` as
// above. Negative channels (scRGB colors outside BT.709) keep their value
// through the black floor (only light in the SDR range is re-shaped) and are
// scaled with the rest by the highlight fit.
void ApplyHdrFix(const HdrFixParams& params, double rgb[3], bool scrgb = true);

} // namespace spikebuster::core
