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
#include <string>
#include <utility>
#include <vector>

#include "core/frame_analysis.h"
#include "core/pacer_protocol.h"
#include "core/strobe_guard.h"

namespace spikebuster::core {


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
// Steady motion (1.97): one entry, the display's own rate, on any display from 48 Hz up.
std::vector<MotionRate> MotionRates(MotionMode mode, double refreshHz, bool displayHas120 = false);

// The mode shows dark refreshes, so it flickers and dims the picture: everything about
// strobing concerns it. Steady motion darkens nothing.
constexpr bool MotionStrobes(MotionMode mode) { return mode != MotionMode::Off && mode != MotionMode::Steady && mode != MotionMode::Display; }

// The rate to use for a saved choice (`contentFps` 0 = the first offered), or
// the nearest one offered. `displayHz` 120 picks the 120 Hz entry when offered.
// contentMilliHz 0 when the mode can't run.
MotionRate PickMotionRate(MotionMode mode, double refreshHz, int contentFps, int displayHz = 0, bool displayHas120 = false);

// 1.60: what the Motion tab's status adds while motion clarity runs (each part
// starts with " · "; empty when all is well). `hold`: the strobing is held steady
// now after the display skipped refreshes; `holds`: how often that happened;
// `missed`: refreshes the display skipped; `selfPaced`: the game runs slower than
// the rate or by its own limiter.
std::wstring MotionHealthText(bool hold, uint64_t holds, uint64_t missed, bool selfPaced);

// 1.63: why motion clarity is not showing, in words. On the first real PC it
// never started and neither the Motion tab nor the report said why.
// "off", "showing", "ready, not showing", "not supported", "failed".
std::wstring MotionStateName(int32_t state);
// 1.97: steady motion's line in the status while it shows: what it costs the graphics card.
std::wstring SteadyCostText(uint32_t compareMicros, uint32_t showMicros);
// One reason (core::MotionWait), as the end of "Not showing because ...". Empty for None.
std::wstring MotionWaitText(int32_t wait);
// The reasons in `seen` (one bit per MotionWait), separated by "; ". Empty for none.
std::wstring MotionWaitsSeenText(uint32_t seen);
// One setup step (core::MotionStep), as the end of "Setup failed at: ...". Empty for None.
std::wstring MotionStepText(int32_t step);
// What the presenter had the last time it could show no picture (kMotionHave*
// bits): "shared images yes, own swap chain yes, game frame yes, copy finished no (shared fence)".
std::wstring MotionHaveText(uint32_t have);
// The Motion tab's status while motion clarity is ready but not showing (the
// game's window isn't in front, which is always so while the tab is read on a
// PC with one display). It says whether it has shown in this game at all.
// `reasons`: the DLL in the game reports them (kMotionReasonsDll).
std::wstring MotionReadyText(bool reasons, uint64_t gameFrames, uint32_t waitSeen);

// What to say in the game, once per game run and state: `told` is the state
// last spoken of (0: nothing yet). Ready-but-not-showing says nothing, so going
// to Flatline's window and back doesn't repeat it.
// 1.98: whether black frames and CRT beam may strobe in a game at all. From 1.64 to 1.97 no
// build could, after the flicker on the first real PC. Now the Experimental build may (EeK's
// go, 2026-12-23), once its flicker warning is accepted, and then only while the proof stands
// on that PC (core::StrobeGuard). The Stable build may not: that is EeK's decision, not a cleanup.
constexpr bool MotionStrobeAllowed(bool experimentalBuild, bool warningAccepted, MotionMode mode) {
    return experimentalBuild && warningAccepted && MotionStrobes(mode);
}

// 1.98: how far a game with black frames or CRT beam is, for the Motion tab, the overlay and the notices.
enum class MotionStage {
    NotAllowed,   // Only measuring: the warning isn't accepted.
    Checking,     // The proof is running, the picture as bright as ever.
    Starting,     // It stands; the picture dims and the strobing starts.
    Strobing,
    NoTiming,     // The display reports no timing, so nothing can be proven.
    NoStandby,    // No steady picture can wait behind each one here (core::StandbyCheck, or the display holds each picture).
    GaveUp,       // Three misses, or (2.17) a check that can't pass. The presenter then ends (kMotionErrorUnsteady ...).
};
struct MotionProof {
    bool checkOnly = false, strobing = false, standby = false;
    StrobeProof state = StrobeProof::Checking;
    StrobeFault last = StrobeFault::None;
    uint32_t failures = 0, clean = 0, needed = 0;   // Misses after the proof stood; seconds without a miss, and those it takes.
};
MotionStage MotionStageOf(const MotionProof& proof);
constexpr bool MotionCantStrobe(MotionStage stage) { return stage == MotionStage::NoTiming || stage == MotionStage::NoStandby || stage == MotionStage::GaveUp; }
// The notice before the strobing starts is over by the time it does: a notice window can cost the display a refresh.
constexpr uint32_t kMotionStartNoticeSeconds = 10;
constexpr bool MotionStartsSoon(MotionStage stage, const MotionProof& proof) {
    return stage == MotionStage::Checking && proof.needed > proof.clean && proof.needed - proof.clean <= kMotionStartNoticeSeconds;
}
// The Motion tab's status before and between strobing; empty while it strobes.
std::wstring MotionStageText(MotionStage stage, const MotionProof& proof);
// "15 seconds", "2 minutes".
std::wstring MotionWaitLength(uint32_t seconds);
// 2.17: why black frames or CRT beam turned itself off (kMotionErrorUnsteady and the three after it) and what to
// use instead, for the notice in the game and, with how to try again, for the Motion tab. Empty for any other reason.
std::wstring MotionEndedText(int32_t error);
std::wstring MotionEndedStatus(int32_t error);

// 1.80: G-SYNC must stay off while Flatline's motion clarity window is up. EeK's
// reports: 1.76, an opaque flip-model window over the whole screen went to the
// display by independent flip and G-SYNC ("full screen only") set each refresh by
// its presents; 1.77, at 254 of 255 opacity the game below went by independent
// flip instead; 1.78, a copied (blt-model) window was turned into a flip-model one
// by Windows 11's "Optimizations for windowed games" and went by independent flip
// again. So Flatline sets fixed refresh (Monitor Technology: Fixed Refresh) in the
// driver profile of each game it runs motion clarity in. The driver reads a
// profile when the game starts: the game needs a restart if it started with G-SYNC
// allowed (`gsyncAppAtStart` 0, core::DriverSync::gsyncApp; -1: not read).
constexpr bool MotionNeedsGameRestart(int64_t gsyncAppAtStart, bool fixedSetNow) { return fixedSetNow && gsyncAppAtStart == 0; }
// 1.83: what to do with fixed refresh for the game in front. `want`: motion clarity is on for
// it; `chosen`: turned on just now; `fixedNow`: set in its profile (by anyone); `listed`: set by
// motion clarity (motionFixedApps); `declined`: unchecked in "Apps that flicker" since then. A game
// that had motion clarity on before 1.80 is set when it starts (1.80 only set it when turned on).
enum class MotionFixedAction { None, Set, Clear };
constexpr MotionFixedAction MotionFixedActionFor(bool want, bool chosen, bool fixedNow, bool listed, bool declined) {
    if (want) return !fixedNow && (chosen || !declined) ? MotionFixedAction::Set : MotionFixedAction::None;
    return listed ? MotionFixedAction::Clear : MotionFixedAction::None;
}
// 1.84: the Motion tab's line on what Flatline changed in the NVIDIA driver for the game
// in front (EeK: it must say exactly what it changes). `on`: motion clarity on for it;
// `fixed`: Fixed Refresh in its profile; `byMotion`: set by motion clarity. Empty without NVIDIA.
// `cantRun` (2.23): motion clarity can't run in this game, so its G-SYNC is left alone.
std::wstring MotionDriverText(bool nvidia, bool on, bool fixed, bool byMotion, bool cantRun, int64_t gsyncAppAtStart);
// 1.84: the games with motion clarity on, "game.exe (Black frames), other.exe (CRT beam)"
// in name order; "none" when there are none.
std::wstring MotionGamesText(const std::vector<std::pair<std::wstring, std::wstring>>& gameAndMode);
// Added to motion clarity's in-game notice while MotionNeedsGameRestart.
// 1.84: it names the driver change (EeK: say exactly what it changes).
constexpr const wchar_t* kMotionRestartNotice = L" Flatline turned G-SYNC off for this game in the NVIDIA driver (Fixed Refresh): restart the game once so it applies.";
// The in-game notice when the check ended. G-SYNC still on until the restart changes the length of the
// refreshes, so no check can pass before it (empty: another reason, MotionEndedText).
std::wstring MotionEndedNotice(int32_t error, bool needsRestart);
// 1.84: a pause worth a notice: the game stopped drawing, or its window is hidden or has no
// size, for 3 s or more (not another window in front: that is the player's own doing).
constexpr bool MotionPauseWorthTelling(int32_t wait, uint64_t pausedMs) {
    return (wait == static_cast<int32_t>(MotionWait::NotDrawing) || wait == static_cast<int32_t>(MotionWait::Hidden) ||
            wait == static_cast<int32_t>(MotionWait::NoSize)) && pausedMs >= 3000;
}
// The report's line: `fixed` set in the game's profile now (or asked for), `byMotion` set by
// Flatline for motion clarity (else from "Apps that flicker").
std::wstring MotionFixedRefreshText(bool nvidia, bool fixed, bool byMotion, bool cantRun, int64_t gsyncAppAtStart);

enum class MotionNotice { None, Showing, CantRun, Checking };

// The presenter's window is up over the game and it presents there, strobed
// (Running) or unchanged (Checking, 1.64): those presents aren't game frames.
constexpr bool MotionPresenterShows(MotionState state) { return state == MotionState::Running || state == MotionState::Checking; }
MotionNotice MotionNoticeFor(int32_t state, int32_t told);

// The mode's name in the game: the overlay and split screen.
const wchar_t* MotionModeName(MotionMode mode);
// Split screen's right label (2.27): the mode, or how long the display check still takes, as both halves
// look the same until then. `checkSeconds` 0: no check runs. `checkOnly`: the flicker warning isn't accepted.
std::wstring MotionSplitLabel(MotionMode mode, bool checkOnly, int checkSeconds);

// The overlay's MOTION row (1.63): there while a mode is picked for the game,
// so the overlay itself says which mode and frame rate run and whether motion
// clarity is showing: "CRT beam · 60 fps", "Black frames · not showing",
// "CRT beam · can't run". `contentMilliHz` 0: no frame rate fits the display.
// `inGame`: Flatline's limiter in the game reports (else it is still starting).
enum class MotionOsdTone { Showing, Waiting, CantRun };
struct MotionOsdRow {
    std::wstring text;
    MotionOsdTone tone = MotionOsdTone::Waiting;
};
MotionOsdRow MotionOsdRowFor(MotionMode mode, int contentMilliHz, bool inGame, int32_t state, MotionStage stage = MotionStage::Strobing);

// What the report says about motion clarity (Experimental build), always, with
// any pacing and also without a game: the setting, this game's choice, the
// state, why it is not showing, the setup step that failed, and the counters.
struct MotionReport {
    bool setting = false;          // Motion clarity (experimental) is checked.
    bool game = false;             // The limiter follows a game.
    std::wstring choice;           // This game's mode and frame rate ("CRT beam, 60 fps · display at 120 Hz"); empty: off.
    bool loaded = false;           // FlatlinePacer.dll runs in the game.
    uint32_t dllVersion = 0;
    int32_t state = 0, error = 0;
    std::wstring api;              // "DirectX 11"; empty: none seen.
    int32_t wait = 0, step = 0, stepError = 0;
    uint32_t waitSeen = 0, shows = 0;
    uint32_t have = 0;             // kMotionHave* bits.
    uint64_t submits = 0, pictures = 0, frames = 0, late = 0, dropped = 0, missed = 0, holds = 0;
    bool hold = false, selfPaced = false, timed = false;
    int32_t gateMicros = 0;
    double refreshHz = 0, ratio = 0;
    std::wstring display;          // The display switch ("switched to 120 Hz from 144 Hz", "couldn't switch: ..."); empty: none.
    // 1.64: the lock check (core::RefreshLock; DLL 1.64 and later).
    bool checkOnly = false, locked = false, ownPace = false;
    uint64_t fast = 0, statPresents = 0, statRefreshes = 0, ownWaits = 0, vblankWaits = 0, presentStatusCount = 0;
    uint32_t lockLosses = 0, turnMicros = 0;
    int32_t presentStatus = 0;
    // 1.68: where each picture landed (core::LandingCheck; DLL 1.68 and later).
    uint64_t landPictures = 0, landOnTime = 0, landShared = 0, landRepeats = 0, landSlips = 0, landLongest = 0;
    uint64_t periodSamples = 0, periodOff = 0, screenSamples = 0;
    uint32_t periodMinNanos = 0, periodMaxNanos = 0;
    int32_t screenMinMicros = 0, screenMaxMicros = 0, screenAvgMicros = 0;
    // 1.72: of the refreshes more than 2% off: noise in the time stamps, really longer, really shorter (DLL 1.72 and later).
    uint64_t periodNoise = 0, periodLong = 0, periodShort = 0;
    uint64_t periodWhole = 0;      // 1.75: of periodLong, a whole number of periods (DLL 1.75 and later).
    // 1.77: game frame to screen, and how long before the vblank pictures go out (0: right after it; DLL 1.77 and later).
    uint64_t ageSamples = 0;
    int32_t ageMinMicros = 0, ageMaxMicros = 0, ageAvgMicros = 0;
    int32_t leadMicros = 0;
    uint32_t leadLates = 0;
    // 1.89: the proof nothing strobes without (core::StrobeGuard; DLL 1.89 and later).
    int32_t proofState = 0, proofLast = 0;
    uint32_t proofFailures = 0, proofs = 0, proofClean = 0, proofNeeded = 0;   // The last two in seconds.
    bool standby = false;          // A steady picture waits behind each one, for a PC that stops for a moment.
    // 1.97, steady motion (`steady`: the mode is on).
    bool steady = false;
    uint64_t steadyAdvanced = 0, steadyRepeats = 0, steadyCuts = 0, steadyTorn = 0, steadyLate = 0;
    uint64_t landMillis = 0;       // 2.00: how long landPictures were on the screen (DLL 2.00 and later; 0: not known).
    uint32_t steadyCompareMicros = 0, steadyShowMicros = 0;
    // 1.75: how Windows shows Flatline's window and the game's own (covered) swap
    // chain, by PresentMon's present mode ("Hardware Composed: Independent Flip");
    // empty: not seen. G-SYNC can only vary the refresh of an independent flip.
    std::wstring ownModel, gameModel;
    // 1.68: the NVIDIA settings for the game (DriverSyncText); empty: none read.
    std::wstring driver;
    // 1.80: MotionFixedRefreshText; empty: motion clarity is off for the game.
    std::wstring fixedRefresh;
};
std::wstring MotionReportText(const MotionReport& r);
// 1.72: what the landing and period checks add up to: "If strobing had run: about 9
// blinks in 432 s while Flatline's window was up (one every 48 s); ...".
std::wstring MotionBlinkText(const MotionReport& r);
// 2.00: the pictures a second the display really showed; the refresh rate as long as `millis` isn't known.
// With G-SYNC or VRR they differ: the first real run said 144 where it was 79.
double MotionPicturesPerSecond(uint64_t pictures, uint64_t millis, double refreshHz);
// 1.77: what the present modes of Flatline's window and the game's own mean for G-SYNC (empty when unknown).
std::wstring PresentModeVrrText(const std::wstring& ownModel, const std::wstring& gameModel);
// 1.77: the delay motion clarity adds (game frame to screen) and when pictures go out.
std::wstring MotionLatencyText(const MotionReport& r);
// 1.89: "Proof that strobing would be safe here: 45 of 120 s without a miss; ...".
std::wstring MotionProofText(const MotionReport& r);

// 1.68: the NVIDIA driver settings that decide whether a present waits for the
// refresh, as they apply to the game: Flatline's presenter runs inside the game,
// so the game's driver profile applies to it too. Values are NVAPI's (the
// Control Panel's "Vertical sync", "Monitor Technology" and "Set up G-SYNC");
// -1: not read. `from`: where the value comes from (DriverSettingFrom).
enum class DriverSettingFrom : int32_t { GameProfile = 0, Global = 1, Base = 2, DriverDefault = 3, NvidiaProfile = 4 };
constexpr int64_t kNvVsyncApp = 0x60925292;      // VSYNCMODE_PASSIVE: "Use the 3D application setting" (the driver default).
constexpr int64_t kNvVsyncOff = 0x08416747;      // VSYNCMODE_FORCEOFF
constexpr int64_t kNvVsyncOn = 0x47814940;       // VSYNCMODE_FORCEON
constexpr int64_t kNvVsyncHalf = 0x32610244;     // VSYNCMODE_FLIPINTERVAL2
constexpr int64_t kNvVsyncThird = 0x71271021;    // VSYNCMODE_FLIPINTERVAL3
constexpr int64_t kNvVsyncQuarter = 0x13245256;  // VSYNCMODE_FLIPINTERVAL4
constexpr int64_t kNvVsyncFast = 0x18888888;     // VSYNCMODE_VIRTUAL: "Fast"
struct DriverSync {
    int64_t vsync = -1, gsyncApp = -1, gsyncGlobal = -1;   // VSYNCMODE, VRR_APP_OVERRIDE, VRR_MODE.
    int32_t vsyncFrom = 0, gsyncAppFrom = 0, gsyncGlobalFrom = 0;
};
// "Vertical sync Off (this game's profile): ...". Empty when nothing was read.
std::wstring DriverSyncText(const DriverSync& d);

// 1.64: what the lock check found, in a few words: "proven: one picture per
// refresh", "NOT locked: the display did not hold 5980 of 6000 pictures",
// "NOT locked: the display counted 6000 presents on 120 refreshes", "not proven
// yet", "nothing measured yet".
std::wstring MotionLockVerdict(bool locked, uint64_t pictures, uint64_t fast, uint64_t statPresents, uint64_t statRefreshes);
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

// LCD image-retention guard (1.34). LCD panels flip each pixel's polarity on
// every refresh, which keeps charge from building up. Motion clarity at an even
// number of refreshes per frame (2 at 144 Hz, 4 at 240 Hz) lights only refreshes
// of the same polarity, and after a long session a faint ghost of still parts
// (HUDs, menus) can stay for a while. The guard moves the light to the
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

// 1.60: motion clarity shows the game's frames on Flatline's own swap chain inside
// the game, one present per refresh. Flatline measures every present of the game's
// process, so those would count as frames (144 "fps" for a 72 fps game): this takes
// them out. `overlayChain` is PacerBlock::motionOverlayChain (0: nothing to remove).
// Returns how many were removed.
size_t DropOverlayPresents(std::vector<FrameRecord>& frames, uint64_t overlayChain);

} // namespace spikebuster::core
