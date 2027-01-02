// Flatline's side of the live limiter: checks a game, loads FlatlinePacer.dll
// into it and writes the cap into the shared block (core/pacer_protocol.h).
//
// One game at a time. Attach() does the checks and the load on a worker thread;
// the UI thread reads the outcome with Status(). SetCap() takes effect on the
// game's next frame.
#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

#include "core/driver_pacing.h"
#include "core/hdr.h"
#include "core/load_cap.h"
#include "core/tear_hide.h"
#include "core/osd_share.h"
#include "core/pacer_protocol.h"

namespace spikebuster::pacer {

enum class HostState {
    Idle,         // Not attached.
    Checking,     // Worker running: anti-cheat check and load.
    Running,      // DLL loaded and the block is open.
    Blocked,      // Not loaded on purpose: `reason` says why (anti-cheat).
    Failed,       // Load or hook failed: `reason` says why.
};

struct HostStatus {
    HostState state = HostState::Idle;
    DWORD processId = 0;
    std::wstring reason;            // One sentence for Blocked and Failed.
    std::wstring antiCheat;         // Anti-cheat found (Blocked, or Running with the override).
    // Copied from the block while Running.
    core::PacerState pacerState = core::PacerState::Loading;
    uint32_t apis = 0;
    uint64_t presents = 0;
    uint64_t pacedFrames = 0;
    uint64_t lateFrames = 0;
    int64_t appliedIntervalUs = 0;
    int64_t avgWaitUs = 0;
    uint64_t heartbeatMs = 0;
    std::wstring lastHook;
    uint32_t dllVersion = 0;
    // Upscaler seen inside the game (see PacerBlock).
    uint32_t upscaler = 0;
    int32_t upscalerQuality = 0;
    int32_t upscalerPreset = -1;
    uint32_t renderWidth = 0, renderHeight = 0, outputWidth = 0, outputHeight = 0;
    uint32_t upscalerHooks = 0;
    uint64_t upscaleTickMs = 0;
    int32_t upscalerGivenQuality = 0;   // 2.12, for the report.
    bool upscalerTranslated = false;
    // Motion clarity (DLL 1.24 and later; see core/motion.h).
    bool motionCapable = false;     // The DLL in the game has the display-paced presenter (1.60 and later).
    core::MotionState motionState = core::MotionState::Off;
    int32_t motionError = 0;
    uint32_t motionApi = 0;
    uint32_t motionFormat = 0;
    double motionRatio = 0;
    double motionRefreshHz = 0;
    uint64_t motionFrames = 0, motionSubframes = 0, motionLate = 0, motionPauses = 0;
    bool motionHdr = false;
    int32_t motionPeakNits = 0;
    int32_t motionAblBudgetNits = 0; // 1.33 bright-scene guard: the TV's full-screen brightness used (0: not running).
    int32_t motionAblLimitNits = 0;  // Nonzero while a bright scene is being held within it.
    int32_t motionQueueKeep = 0;     // 1.33: refreshes kept queued (0: old pacing).
    // 1.60 (the presenter on Flatline's own thread; see PacerBlock).
    uint64_t motionMissed = 0;       // Refreshes the display repeated (Windows or the GPU was late).
    uint64_t motionDropped = 0;      // Game frames that were never shown (the game ran ahead).
    uint64_t motionOverlayChain = 0; // Flatline's own swap chain in the game: its presents aren't game frames.
    bool motionHold = false;         // Held steady (no strobing) after repeated misses.
    bool motionSelfPaced = false;    // The game sets its own pace (slower than the scan, or its own limiter).
    // 1.63: why it is not showing (DLL 1.63 and later; see PacerBlock).
    bool motionReasons = false;      // The DLL in the game reports the fields below.
    bool motionTimed = false;        // The display reports when each picture went up.
    int32_t motionGateMicros = 0;    // How long the game's last frame was held back.
    int32_t motionWait = 0;          // core::MotionWait: why it is not showing now.
    uint32_t motionWaitSeen = 0;     // One bit per MotionWait seen in this run.
    uint32_t motionShows = 0;        // Times Flatline's window went up over the game.
    int32_t motionStep = 0;          // core::MotionStep that failed last.
    int32_t motionStepError = 0;
    uint32_t motionSetup = 0;        // core::kMotionWay* bits: how a Vulkan game's frames come over.
    uint32_t motionHave = 0;         // core::kMotionHave* bits: what the presenter had when it could show nothing.
    uint64_t motionSubmits = 0;      // Game frames handed to the presenter.
    // 1.64: the proof that the display takes one picture per refresh (DLL 1.64 and later; see PacerBlock).
    bool motionCheckOnly = false;    // The DLL only measures: nothing is strobed.
    bool motionLocked = false;       // Proven now.
    bool motionOwnPace = false;      // The display does not hold pictures: the presenter waits for every refresh itself.
    uint64_t motionFast = 0;         // Pictures the display did not hold.
    uint64_t motionStatPresents = 0, motionStatRefreshes = 0;   // The display's own count.
    uint64_t motionOwnWaits = 0, motionVblankWaits = 0;         // Times the presenter waited for the refresh itself.
    uint64_t motionPresentStatusCount = 0;
    uint32_t motionLockLosses = 0;
    uint32_t motionTurnMicros = 0;   // A picture's turn (plan, draw, present).
    int32_t motionPresentStatus = 0;
    // 1.68: where each picture landed, by the display's own count (DLL 1.68 and later; see PacerBlock).
    bool motionLanding = false;      // The DLL in the game reports the fields below.
    uint64_t motionLandPictures = 0, motionLandOnTime = 0, motionLandShared = 0, motionLandRepeats = 0, motionLandSlips = 0, motionLandLongest = 0;
    uint64_t motionPeriodSamples = 0, motionPeriodOff = 0;
    uint32_t motionPeriodMinNanos = 0, motionPeriodMaxNanos = 0;
    uint64_t motionScreenSamples = 0;
    int32_t motionScreenMinMicros = 0, motionScreenMaxMicros = 0, motionScreenAvgMicros = 0;
    // 1.72: refreshes more than 2% off: noise in the time stamps, or really longer / shorter (DLL 1.72 and later).
    bool motionPeriodJudged = false;
    uint64_t motionPeriodNoise = 0, motionPeriodLong = 0, motionPeriodShort = 0;
    uint64_t motionPeriodWhole = 0;   // 1.75 (DLL 1.75 and later): long refreshes a whole number of periods long.
    // 1.77 (DLL 1.77 and later): game frame to screen, and the present lead before the vblank.
    uint64_t motionAgeSamples = 0;
    int32_t motionAgeMinMicros = 0, motionAgeMaxMicros = 0, motionAgeAvgMicros = 0;
    int32_t motionLeadMicros = 0;
    uint32_t motionLeadLates = 0;
    bool wow64 = false;             // 1.91: the game is a 32-bit program.
    // 1.89 (DLL 1.89 and later): the proof nothing strobes without (PacerBlock::motionProof*).
    int32_t motionProofState = 0, motionProofLast = 0;
    uint32_t motionProofFailures = 0, motionProofs = 0, motionProofClean = 0, motionProofNeeded = 0;
    bool motionStandby = false;
    bool motionStrobing = false;    // 1.98: it strobes right now.
    // 1.97, steady motion: pictures moved on, frames that were the one before again, frames shown as they were
    // (a cut), and the graphics card's time for each game frame and each refresh.
    uint64_t steadyAdvanced = 0, steadyRepeats = 0, steadyCuts = 0, steadyTorn = 0, steadyLate = 0;
    uint64_t motionLandMillis = 0;  // 2.00.
    uint32_t steadyCompareMicros = 0, steadyShowMicros = 0;
    uint32_t presentApi = 0;        // The API the game presents with (DLL 1.29 and later; PacerBlock::presentApi).
    // 1.81 (DLL 1.81 and later): how the DLL found the game's DXGI Present (core::DxgiJoin),
    // and the tool that wraps new swap chains ("ReShade" or a file name) when that is why.
    int32_t dxgiJoin = 0;
    std::wstring dxgiWrapper;
    // Low latency pacing (DLL 1.39 and later; core/low_latency.h).
    core::GpuCutState gpuCutState = core::GpuCutState::Off;
    int32_t leadUs = 0;
    int32_t gpuFrameUs = 0;
    int32_t gpuQueuedMilli = -1;
    int32_t gpuCutWaitUs = 0;
    uint64_t gpuCutFrames = 0;
    // NVIDIA driver low latency (DLL 1.57 and later; core/driver_pacing.h).
    core::DriverPacingState driverPacingState = core::DriverPacingState::Off;
    int32_t driverIntervalUs = 0;
    // The load-based cap (DLL 1.90 and later; core/load_cap.h).
    core::LoadCapState loadCapState = core::LoadCapState::Off;
    double loadCapFps = 0;           // The cap in force.
    int32_t loadCapWorkUs = 0;
    uint32_t loadCapDrops = 0, loadCapRaises = 0;
    uint64_t loadCapFrames = 0, loadCapMissed = 0;
    // Hide tearing (DLL 2.24 and later; core/tear_hide.h).
    core::TearHideState tearState = core::TearHideState::Off;
    double tearFps = 0;              // The rate the game is held to; 0: the cap's.
    double tearScreenHz = 0;
    int32_t tearBeforeUs = 0;
    uint32_t tearFrames = 0, tearRepeats = 0, tearDrains = 0, tearWaiting = 0;
    // HDR status of the game's DXGI swap chain (DLL 1.41 and later; core/hdr.h).
    core::HdrSignal hdrSignal = core::HdrSignal::Unknown;
    int32_t hdrColorSpace = -1;
    uint32_t hdrFormat = 0;
    bool hdrGuessed = false;
    bool hdrDisplayOn = false;
    int32_t hdrFixState = 0;         // core::HdrFixState (DLL 1.42 and later).
    int32_t sdrHdrState = 0;         // core::SdrHdrState (DLL 1.43 and later).
    uint32_t sdrHdrSeen = 0;   // 2.19: PacerBlock::sdrHdrSeen.
    int32_t sdrHdrReason = 0;        // core::SdrHdrReason.
    core::HdrMadeBy hdrMadeBy = core::HdrMadeBy::Game;   // DLL 1.58 and later.
};

// What Flatline asks the DLL for (see PacerBlock's motion fields).
struct MotionRequest {
    core::MotionMode mode = core::MotionMode::Off;
    int contentMilliHz = 0;
    int gainMilli = 0;
    int gammaMilli = 0;
    bool compare = false;
    bool lcd = false;               // 1.34: the display is an LCD (image-retention guard).
    bool anyRate = false;           // 1.97: strobe at any frame rate (PacerBlock::motionAnyRate).
    bool mayStrobe = false;         // 1.98: core::MotionStrobeAllowed (PacerBlock::motionMayStrobe).
    int crtScan = 0;                // 1.49: CRT beam's scan, core::CrtScan (0 rolling, 1 global refresh).
    bool operator==(const MotionRequest&) const = default;
};

// 1.42: the fixes for HDR games (see PacerBlock's hdrFix fields, core/hdr_fix.h).
struct HdrFixRequest {
    bool on = false;
    bool blackFloor = false;
    int targetNits = 0;        // -1: the display's peak; 0: no highlight fitting.
    int brightnessPct = 100;
    int whiteNits = 203;
    int gamePeakNits = 0;      // 1.50: the game's own peak (its HDR menu); 0: none (10,000).
    bool compare = false;
    bool operator==(const HdrFixRequest&) const = default;
};

// 1.43: SDR to HDR (see PacerBlock's sdrHdr fields, core/sdr_hdr.h).
struct SdrHdrRequest {
    bool on = false;
    bool holdGame = false;      // 2.16: on from the DLL's first moment in a starting game, whose first device waits for it.
    bool testDisplay = false;   // Tests only: take the game's display for one in HDR.
    int peakNits = 500;
    int whiteNits = 200;
    int fullFrameNits = 0;     // Bright-scene limit; 0 = off.
    bool srgb = false;
    int highlights = 1;        // 1.51: core::SdrHdrHighlights (Off is sent as peak = white).
    int colors = 100;          // 2.19: percent.
    bool operator==(const SdrHdrRequest&) const = default;
};

// What a starting game is asked from the DLL's first moment. Given with Attach: its thread may load the DLL before
// anything asked for later arrives.
struct StartRequest {
    MotionRequest motion;
    SdrHdrRequest sdrHdr;
    core::DriverPacingRequest driverPacing = core::DriverPacingRequest::Off;
    bool wholeFrames = false;   // 2.26: Hide tearing.
};

// FlatlinePacer.dll is next to Flatline.exe.
bool DllAvailable();

// Starts checking and loading into `processId` unless already attached to it.
// Attaching to another process detaches from the previous one first.
// allowAntiCheat: the user's per-game override; load even when anti-cheat is found.
// A different value for the same process re-runs the check.
// starting (1.25): the game was seen starting; waits for Windows to set it up, then loads the DLL with these.
void Attach(DWORD processId, bool allowAntiCheat = false, const StartRequest* starting = nullptr);
// Sets the previous game's cap to pass-through and forgets it. keepCap leaves
// the cap running in that game (another app came to the front, the game still runs).
void Detach(bool keepCap = false);
// Games that kept their cap in the background run free; the rest of what Flatline does in them stays (2.08).
void UncapKept();
// Flatline is closing: Detach, and the games that kept their cap in the background let their frames through too (2.05).
void ReleaseAll();
DWORD AttachedProcess();

// fps <= 0 passes frames through. Ignored until Running.
void SetCap(double fps, core::PacingPoint point, bool ramp);
// Low latency's GPU lag cut on or off (DLL 1.39 and later; PacerBlock::gpuCut).
void SetGpuCut(bool on);
// 1.90: the lowest cap for heavy scenes, 0 = the cap never moves (DLL 1.90 and later; PacerBlock::loadCapLowMilliFps).
void SetLoadCap(int lowFps);
// 2.24: Hide tearing (DLL 2.24 and later). The game gets the highest even share of the refreshes up to `capFps` (0: all);
// `moveMilli` moves the tear line, in 1/1000 of the screen.
void SetTearHide(core::TearHideWay way, double capFps, int moveMilli);
// 1.57: NVIDIA driver low latency (DLL 1.57 and later; PacerBlock::driverPacing). Before Running too:
// written as the DLL answers, in time for a Vulkan game to make its device (2.22).
void SetDriverPacing(core::DriverPacingRequest request);

// Ignored until Running with a 1.24 DLL. Takes effect on the game's next frame.
void SetMotion(const MotionRequest& request);

// Ignored until Running with a 1.42 DLL. Takes effect on the game's next frame.
void SetHdrFix(const HdrFixRequest& request);

// 1.43 DLL and later. Kept for the attached game and written as soon as the DLL
// answers (call it right after Attach, so a starting game gets it before it
// makes its swap chain). Turning it on wakes the DLL to put its hooks in.
void SetSdrHdr(const SdrHdrRequest& request);

HostStatus Status();

// 1.85: hands the overlay's picture (top-down premultiplied BGRA, screen position)
// to the attached game's motion clarity, which draws it inside its own picture.
// True while it does: Flatline's own overlay window can stay hidden. Ten times a
// second is fine; it writes nothing unless motion clarity is on for the game.
bool ShareOverlay(const core::OsdPicture& picture, const uint32_t* pixels);
#if FLATLINE_SCREENSHOTS
// Screenshot build only: what Status() reports while no game is attached (sample data for the README pictures).
void SetSampleStatus(const HostStatus& status);
#endif

// The anti-cheat found in a game now (core::DetectAntiCheat), or empty. The check Attach() makes too.
// `checked`: false when Windows didn't let Flatline look into the game.
std::wstring FindAntiCheat(DWORD processId, bool& checked);

// Full paths of the modules loaded in a process (64- and 32-bit). Empty on failure.
std::vector<std::wstring> ModulePaths(DWORD processId);
// Full paths of the game's DLLs; false when it can't be read (anti-cheat).
bool ReadModulePaths(DWORD processId, std::vector<std::wstring>& paths);

} // namespace spikebuster::pacer
