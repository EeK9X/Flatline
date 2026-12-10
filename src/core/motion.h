// Flatline core: motion clarity (1.24).
//
// A sample-and-hold display (every LCD and OLED, the Samsung S90F included) keeps
// each frame lit for the whole refresh, and the eye, following a moving object,
// smears it across that time: the blur is proportional to how long each frame
// stays lit (its persistence, or MPRT). A CRT lit each line for about a
// millisecond; NVIDIA's G-SYNC Pulsar strobes an LCD backlight once per frame,
// in step with variable refresh. An OLED has no backlight to strobe, but with
// more refreshes than game frames, software can light each game frame on only
// some of them and show black (or a fading scan) on the rest:
//
//   BlackFrames  black frame insertion: the frame on its first refresh, black on
//                the others. 72 fps at 144 Hz has the persistence of 144 fps.
//   CrtBeam      Blur Busters' CRT beam simulator (Mark Rejhon and Timothy Lottes,
//                MIT license): a rolling scan from top to bottom with phosphor
//                fade, in linear light, so brightness per pixel is preserved and
//                bright pixels last longer than dark ones. Works at fractional
//                ratios too (60 fps at 144 Hz is 2.4 refreshes per frame).
//   Pulsar       black frames with G-SYNC: each game frame lit for one refresh
//                at the top refresh rate, then black until the next frame comes,
//                at any frame rate up to half the refresh rate. HDR games get the
//                lit refresh brightened to make up for the black time, as
//                Pulsar's backlight does.
//
// This file holds the numbers both sides agree on (frame-rate choices, the
// subframe schedule, default brightness) and the beam formula's CPU twin for
// the unit tests; the GPU version is in src/pacer/motion_shader.h.
//
// No Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "core/frame_analysis.h"
#include "core/pacer_protocol.h"

namespace spikebuster::core {

const wchar_t* MotionModeName(MotionMode mode);

// Lowest game frame rate a mode may flicker at. Below about 55 Hz flicker is
// harsh for most people (CRTs ran at 60 Hz and up for a reason).
constexpr double kMotionMinFlickerHz = 55.0;
constexpr int kMotionMaxRatio = 8;

// One game frame rate a mode can run at on a display.
struct MotionRate {
    int contentMilliHz = 0;   // Game frame rate, 1/1000 fps (exact: refresh / ratio).
    double ratio = 0;         // Refreshes per game frame.
    bool fractional = false;  // CrtBeam only: not a whole number of refreshes.
    int displayHz = 0;        // 1.31: 120 = Flatline runs the display at 120 Hz for this rate (0: as it is).
};

// 60 fps games (1.31). 60 fps fits no whole number of refreshes at 144 Hz (2.4),
// so black frames and Pulsar-style would run them at 72 and pause again and
// again. A 144 Hz display that also has a 120 Hz mode can run 60 fps games at
// exactly two refreshes each: Flatline switches the display to 120 Hz while the
// game runs (only for as long as it runs; Windows' own setting is not changed).
// That also keeps G-SYNC well inside its range. Offered when the display is
// above 125 Hz, has a 120 Hz mode, and 60 isn't already a whole share of it.
constexpr int kMotion120Hz = 120;
bool MotionOffers120(double refreshHz, bool displayHas120);

// The rates a mode offers at `refreshHz`, highest first. BlackFrames: refresh / 2,
// refresh / 3 ... down to kMotionMinFlickerHz. CrtBeam adds 60 fps when the
// refresh is no whole multiple of 60 (2.4 at 144 Hz). Pulsar: one entry,
// "up to" refresh / 2. With `displayHas120` (see MotionOffers120) every mode
// ends with "60 fps at 120 Hz". Empty below 110 Hz (no room for a dark refresh).
std::vector<MotionRate> MotionRates(MotionMode mode, double refreshHz, bool displayHas120 = false);

// The rate to use for a saved choice (`contentFps` 0 = the first offered), or
// the nearest one offered. `displayHz` 120 picks the 120 Hz entry when offered.
// contentMilliHz 0 when the mode can't run.
MotionRate PickMotionRate(MotionMode mode, double refreshHz, int contentFps, int displayHz = 0, bool displayHas120 = false);

// Auto (the default frame rate, 1.31): full rate (refresh / 2) for games that
// reach it; a game that holds about 60 fps but not the full rate gets 60 fps at
// 120 Hz instead. True for a measured game frame rate that fits 60 fps.
bool MotionAutoFits60(double gameFps);
// 1.58: the game doesn't hold the motion clarity rate. `late` is the number of
// cycles that showed the frame before again, `shown` the game frames shown, both
// over the same second or so. A 60 fps game on a 72 fps scan is late in 1 of 6
// cycles; a game that hitches now and then stays far below 1 in 10.
bool MotionGameBehind(uint64_t late, uint64_t shown);
// 1.58: what the Motion tab's status adds while motion clarity runs (each part
// starts with " · "; empty when all is well). `hold`: the strobing is held steady
// now after the display skipped refreshes; `holds`: how often that happened;
// `missed`: refreshes the display skipped; `selfPaced`: the game runs slower than
// the rate or by its own limiter.
std::wstring MotionHealthText(bool hold, uint64_t holds, uint64_t missed, bool selfPaced);

// "72 fps · 2 refreshes each", "60 fps · 2.4 refreshes each", "Up to 72 fps",
// "60 fps · display at 120 Hz", "Up to 60 fps · display at 120 Hz".
std::wstring MotionRateLabel(MotionMode mode, const MotionRate& rate);

// Refreshes per game frame for a measured refresh rate and wanted content rate.
// Whole numbers within 3% snap (72 at 143.86 Hz is 2). integerOnly rounds always.
double MotionRatio(double refreshHz, double contentHz, bool integerOnly);

// Brightness ("gain"): the average light of the picture against the game
// without motion clarity. A pixel's light for one game frame is gain x ratio x
// its brightness, in refreshes of full brightness, packed into as few refreshes
// as it fits in (Timothy Lottes' variable per-pixel persistence). So:
//   - BlackFrames at 1/ratio (50% at 2 refreshes) is pure black frames: every
//     pixel lit for one refresh, the sharpest picture, half the light.
//   - Higher: brighter. A pixel that no longer fits in one refresh spills into
//     the next, so dark and mid tones stay sharp and bright areas blur a little
//     more. At 100% only pixels below half brightness stay sharp; bright skies,
//     white text and highlights look as blurred as without motion clarity.
//   - CrtBeam: Blur Busters' GAIN_VS_BLUR, the same trade.
// In HDR the lit refresh can go brighter than the game's own white (up to the
// display's peak), so 100% keeps nearly the whole picture sharp at the game's
// own brightness: HDR always runs at 100% (1.31), the setting is for SDR.
double MotionDefaultGain(MotionMode mode, double ratio, bool hdr);
double MotionMinGain(MotionMode mode, double ratio);
constexpr double kMotionMaxGain = 1.0;

// The subframe schedule (all modes but Pulsar). Subframe g covers refresh
// [g, g + 1) in refresh units; game frame c's scan starts at c * ratio. Frame c
// is presented on the subframes that end inside its own period, which then
// need no later frame: g + 1 in (c * ratio, (c + 1) * ratio].
struct SubframeSchedule {
    double ratio = 2.0;
    int64_t frame = 0;          // Game frames scheduled so far.
    int64_t nextSubframe = 0;   // First subframe not yet presented.

    void Reset(double newRatio) { ratio = newRatio; frame = 0; nextSubframe = 0; }
    // Subframes for the next game frame and where the first one starts within its
    // period (the shader's window start; later ones are +1, +2 ...). Advances.
    int NextFrame(double& firstWindowStart);
};

// Pulsar: how much brighter to make the lit refresh so the average stays as at
// a steady half refresh rate: frame time / (2 x refresh period), 1..maxBoost.
double PulsarBoost(double frameMs, double refreshHz, double maxBoost);

// Pulsar, SDR (no headroom to brighten): the share of the frame's own light
// shown on the held refresh (the one G-SYNC keeps up until the next frame) so
// the average brightness stays at `average` when the game runs below refresh / 2.
// 0 at full rate (pure black hold); a dim hold is a little blur on a slow frame
// instead of a brightness pump. average is gain x ratio / 2 (0.5 by default).
double PulsarHold(double frameMs, double refreshHz, double average);

// Pulsar-style's frame clock (1.27). On an OLED the dark refresh lasts until
// the next frame, so any wobble in the game's frame times changes how long each
// frame stays lit against dark, and the picture flickers (as OLEDs do with
// VRR). So every lit refresh comes after the same time, the period: two
// refreshes (72 fps at 144 Hz) while the game keeps up, the same as black
// frames; with G-SYNC, longer when it can't, raised at once when frames come
// late and lowered slowly once the game has had room for 2 seconds, so the
// brightness compensation changes smoothly too. All times in one unit (QPC
// ticks in the DLL); `second` is one second in that unit.
struct PulsarCadence {
    double minPeriod = 0;      // Just under two refreshes: V-SYNC does the exact timing.
    double twoRefreshes = 0;
    double maxPeriod = 0;      // 50 fps.
    double second = 1;
    double period = 0;         // Current time between lit refreshes.
    double workPeak = 0;       // Recent longest time the game takes from its release to its next frame.
    double slack = 0;          // How long the game has had room to spare.

    void Reset(double twoRefreshTime, double oneSecond);
    // One game frame: `interval` since the last frame came, `lateBy` how long
    // after its lit refresh was due it came (0 or less: in time), `waits` how
    // long Flatline itself waited in between (before the present and before
    // letting the game go), `releaseWait` the second of these, `work` from
    // letting the game go to this frame. Returns true when the period went up.
    bool Update(double interval, double lateBy, double waits, double releaseWait, double work);
    // How long before the next lit refresh to let the game go.
    double Lead() const;
};

// When motion clarity pauses because the game fell behind (1.31). Rules:
//   - A stall (over 250 ms: loading, alt-tab) is ignored: the picture froze
//     anyway, and pausing afterward would only change the brightness.
//   - Fixed-rate modes: a frame later than `lateLimit` made the display repeat
//     a refresh (a flash). Three within 2 s pause.
//   - Pulsar-style (`sustained`): a late frame only stretches one dark refresh
//     (G-SYNC holds it), so single slow frames don't count; it pauses only when
//     the last 50 frames averaged slower than `lateLimit` (below 50 fps).
//   - Resume once every frame has kept within `keepLimit` for 3 s. A pause that
//     comes within 30 s of the last resume waits longer: 10 s, then 30 s, so a
//     game on the edge doesn't switch on and off; 60 s without a pause resets it.
// Times in one unit (QPC ticks in the DLL); `second` is one second in it.
struct MotionPauseGuard {
    enum class Change { None, Paused, Resumed };
    bool paused = false;
    uint64_t late = 0;          // Late frames counted.
    uint64_t pauses = 0;        // Times paused.

    void Reset(double oneSecond);
    // One game frame at `now`, `interval` after the one before (0: the first).
    Change Update(double now, double interval, double lateLimit, double keepLimit, bool sustained);
    // How long the game must keep up before the next resume.
    double ResumeAfter() const;

private:
    double m_second = 1;
    double m_lateTimes[3]{};
    int m_lateCount = 0;
    double m_recent[50]{};
    int m_recentCount = 0;
    int m_recentNext = 0;
    double m_recentSum = 0;
    double m_pausedAt = 0;
    double m_goodSince = -1;
    double m_resumedAt = -1;
    int m_level = 0;            // 0: 3 s, 1: 10 s, 2: 30 s.
};

// Shorter present queue for black frames and CRT beam (1.33). Flatline lets
// the game go at an even pace just above the planned rate and lets V-SYNC do
// the exact timing, so the queue of presented refreshes slowly fills to the
// driver's limit (about three refreshes), and every frame waits that long
// before it is seen: input lag. Where the swap chain tells when the refresh on
// screen started and how many are queued behind it (DXGI frame statistics),
// Flatline now holds the game until only this frame's refreshes are left, plus
// enough for the game's longest recent frame and a margin; then its next frame
// is drawn just in time. A frame that still comes late widens the margin by a
// refresh (up to three, which is the old behavior); 20 s without one narrows
// it again. Times in one unit (QPC ticks in the DLL); `second` is one second.
// The idea follows BFI Presenter's just-in-time release (artzox, GPL-3.0;
// written here from its description, no code taken).
struct MotionQueueDepth {
    static constexpr int kMaxExtra = 3;
    double workPeak = 0;       // The game's longest recent frame (release to its next present).
    int extra = 0;             // Refreshes added after late frames.
    double cleanSince = -1;

    void Reset() { *this = MotionQueueDepth{}; }
    // One game frame: `work` from letting the game go to this frame (0: unknown),
    // `late` true when it came too late (a refresh was repeated).
    void Update(double work, bool late, double now, double second);
    // Refreshes to leave queued when letting the game go (`count`: this frame's).
    int Keep(int count, double refresh, double second) const;
    // When to let the game go: `shownAt` is when the refresh on screen started,
    // `queued` how many presents are behind it. Returns 0 when there's no need
    // to wait (or the data looks wrong), else the time.
    double ReleaseAt(double shownAt, int queued, int count, double refresh, double now, double period, double second) const;
};

// LCD image-retention guard (1.34). An LCD drives every refresh with the
// opposite voltage of the one before, so over time it evens out. With motion
// clarity at an even number of refreshes per frame (2 at 144 Hz, 4 at 240 Hz)
// every lit refresh gets the same voltage, and long sessions can leave a
// temporary ghost of the image (HUDs, menus). The guard moves the light to the
// neighboring refresh now and then, so the lit refreshes take turns:
//   - 2 refreshes per frame: every 5 s the light slides to the other refresh
//     within half a second (Blur Busters' advice for 2:1, "Sudden"). While it
//     slides the light is shared by both refreshes, a brief softening of motion.
//   - 4 or more (even): a slow continuous slide there and back, 500 s each way
//     ("Gradual"); halfway the cycle is still dark half the time.
//   - Odd or fractional ratios (3, 2.4): the lit refresh alternates by itself.
//   - Pulsar-style: not covered (its dark refresh is held by G-SYNC for a
//     varying time, so light can't move into it).
// The brightness per frame never changes, only which refresh carries it. The
// shader shifts each frame's light by `phase` refreshes (0 or 1 when still).
// After BFI Presenter's LCD saver and the Blur Busters CRT beam simulator's LCD
// Saver (ideas only, no code taken).
enum class LcdSaverStyle { Off, Sudden, Gradual };
LcdSaverStyle LcdSaverFor(double ratio);
// The light's shift in refreshes (0..1) at time `now`; `second` is one second in that unit.
double LcdSaverPhase(LcdSaverStyle style, double now, double second);

// Bright-scene guard for OLED displays (1.33, HDR only). An OLED limits how
// much light the whole screen may give at once (ABL: full-screen white is far
// dimmer than a small highlight). With motion clarity the lit refresh carries
// the light of the dark ones too, so in a bright HDR scene it can ask for twice
// the TV's full-screen limit, and the TV dims that refresh (bright scenes pump
// or look duller than the game). The guard measures the lit refresh and keeps
// its average within the TV's full-screen brightness (Windows' MaxFullFrame
// value for the display), or within the game's own average when the game alone
// already asks for more:
//   - Black frames: the light per refresh is capped at a "ceiling"; what doesn't
//     fit spills into the next refresh (as the Brightness setting's spill does),
//     so the picture keeps its brightness and only bright areas lose some
//     sharpness while the scene is bright.
//   - Pulsar-style: its dark refresh must stay dark (G-SYNC holds it for a
//     varying time), so the lit refresh is dimmed instead, smoothly.
// The idea follows BFI Presenter's ABL guard (artzox, GPL-3.0; written here from
// its description, no code taken).
//
// The GPU writes a histogram of the lit refresh's light (per sample of a 64 x 36
// grid: luminance in refreshes of the display's peak, before any ceiling): bin b
// holds the samples below AblBinUpper(b) and at or above the bin before; the
// last bin holds everything at or above the peak. Per bin: count, then sum.
constexpr int kAblBins = 16;
constexpr int kAblGridX = 64;
constexpr int kAblGridY = 36;
// Budget used when Windows doesn't know the display's full-screen brightness
// (about what QD-OLED TVs and monitors hold on a full white screen).
constexpr double kAblDefaultBudgetNits = 250.0;
double AblBinUpper(int bin);
// The display's full-screen budget from Windows' value (0: unknown) and peak.
double AblBudgetNits(double maxFullFrameNits, double peakNits);
// Average light of the lit refresh (fraction of peak) with every sample capped at `ceiling`.
double AblDemand(const float* bins, double ceiling);
// The game's own average light (fraction of peak); `lightPerFrame` is the factor
// the histogram's light carries (ratio x gain x boost).
double AblGameAverage(const float* bins, double lightPerFrame);
// Black frames: highest ceiling (fraction of peak, at most 1) that keeps the lit
// refresh within the budget (or the game's own average when that is higher).
double AblTargetCeiling(const float* bins, double peakNits, double budgetNits, double lightPerFrame);
// Pulsar-style: brightness factor (at most 1) for the lit refresh, same limit.
double AblTargetScale(const float* bins, double peakNits, double budgetNits, double lightPerFrame);

// Smooths the guard per frame: down quickly (the TV's limit reacts within a
// few frames), back up over about a second, so the change is never a jump.
struct AblSmoother {
    double value = 1.0;
    void Reset() { value = 1.0; }
    double Update(double target);
};

// CPU twin of the shader for one color channel in linear light (0..1 of the
// display's white): light frame c (n0), c-1 (n1) and c-2 (n2) put into the
// refresh window [windowStart, windowStart + 1) at scan position `tube` (0 top,
// 1 bottom; 0 everywhere for BlackFrames).
double BeamLight(double n0, double n1, double n2, double tube, double ratio, double gain, double windowStart);

// CRT beam scan (1.49). Rolling: Blur Busters' default, each row lit in turn
// from top to bottom. Global refresh: Blur Busters' "global refresh" scan
// (SCAN_DIRECTION 0, an instant-scanout CRT, or black frames with a phosphor
// fade): every row lit at the same moment. A rolling scan relies on the display
// adding up a row's light exactly when it is split over two refreshes; a display
// whose response isn't a pure power law (another gamma, crushed near-black,
// brightness limiting) shows that as horizontal bands, which move at fractional
// ratios. With global refresh every row is split the same way, so there is
// nothing to show as a band: a mismatch only changes the whole picture's
// brightness. Its flicker is that of black frames (the whole screen at once),
// so it suits whole ratios (2, 3, 4 ...) best, as Blur Busters advise.
//
// Rolling, sharper (1.52): Timothy Lottes' anti scan-and-hold row timing from
// his rolling black frame shaders (RBF, BF2; MIT, (c) 2024 Timothy Lottes & Mark
// Rejhon). In the rolling scan, rows whose start falls mid-refresh have their
// light split over two refreshes: held twice as long (more blur) and dependent
// on the display adding the halves up exactly (bands). Each start's fraction q
// becomes q^8 / (q^8 + (1 - q)^8), so it moves quickly past the middle: most
// rows light in one refresh, with thin soft seams between bands. Each refresh
// still lights only its share of the screen (unlike global refresh), and the
// light per frame is unchanged, only when it shows.
enum class CrtScan : int32_t { Rolling = 0, Global = 1, Sharp = 2 };
constexpr int kCrtScanCount = 3;
CrtScan CrtScanFromInt(int value);

// Colors kept together (1.49). The original formula spreads each color channel
// on its own: a bright, saturated pixel's strong channel spills into the next
// refresh while its weak ones fit in the first, so the sharp first refresh is
// grayer than the pixel (its weak channels are at full strength, its strong one
// is capped) and the spilled refresh carries only the strong channel, a colored
// trail. Timothy Lottes fixed this "graying" in his later versions with an
// energy reservoir that keeps the color ratio; Flatline's own stateless take
// (written before his MIT code was at hand): every channel follows the brightest
// channel's timing, scaled to its own share. Each refresh then shows the pixel's own color,
// and the light per frame is exactly the same as before.
//
// The shader's scan value, shared by every graphics API: 1 adds the rolling
// scan, 2 keeps colors together, 4 sharpens the rolling scan (1.52). Black
// frames and Pulsar-style: 0 (unchanged).
constexpr int kShaderScanRolling = 1;
constexpr int kShaderScanKeepColors = 2;
constexpr int kShaderScanSharp = 4;
// A row's start in refreshes after the sharpening (1.52, the shader's Sharpen):
// whole numbers stay, fractions move quickly past one half.
double SharpenStart(double start);
int MotionShaderScan(MotionMode mode, CrtScan scan);

// CPU twin of the shader for one pixel (linear light, 0..1 of the display's
// white, three channels) with the scan value above; `tube` is the row's
// position (0 top, 1 bottom), used only with kShaderScanRolling; `phase` is the
// LCD guard's shift, added after the sharpening as in the shader.
void BeamLightRgb(const double n0[3], const double n1[3], const double n2[3], double tube, double ratio, double gain,
                  double windowStart, int shaderScan, double out[3], double phase = 0.0);

// SDR gamma encoding used by the shader (pure power law, as Blur Busters advise).
double MotionDecode(double encoded, double gamma);
double MotionEncode(double linear, double gamma);

// 1.58: motion clarity shows the game's frames on Flatline's own swap chain inside
// the game, one present per refresh. Flatline measures every present of the game's
// process, so those would count as frames (144 "fps" for a 72 fps game): this takes
// them out. `overlayChain` is PacerBlock::motionOverlayChain (0: nothing to remove).
// Returns how many were removed.
size_t DropOverlayPresents(std::vector<FrameRecord>& frames, uint64_t overlayChain);

} // namespace spikebuster::core
