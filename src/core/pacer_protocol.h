// Flatline core: the shared-memory block between Flatline.exe and
// FlatlinePacer.dll (the live limiter inside the game).
//
// FlatlinePacer.dll creates the block when it loads, named
//   Local\FlatlinePacer.<game process id>
// Flatline.exe opens it and writes the cap; the DLL reads it on every frame,
// so a new cap applies on the next frame without restarting the game.
// The DLL writes its state and counters back.
//
// Each field is 32 or 64 bits wide and naturally aligned, so a single read or
// write of one field is atomic on x64. No Windows headers.
#pragma once

#include <cstddef>
#include <cstdint>

namespace spikebuster::core {

constexpr uint32_t kPacerMagic = 0x4C54464Cu;   // "FLTL"
constexpr uint32_t kPacerProtocol = 1;
constexpr const wchar_t* kPacerDllName = L"FlatlinePacer.dll";       // 64-bit games.
constexpr const wchar_t* kPacer32DllName = L"FlatlinePacer32.dll";   // 32-bit games.
constexpr const wchar_t* kPacerBlockPrefix = L"Local\\FlatlinePacer.";

// Where the pacer waits.
enum class PacingPoint : int32_t {
    Smooth = 0,       // Before Present: the flattest frame times on screen.
    LowLatency = 1,   // 1.39: the game starts a learned lead before its slot and the frame waits at Present for the rest
                      // (low input lag, flat frame times); optionally the GPU lag cut (core/low_latency.h).
};

// Graphics APIs the pacer hooked (bit mask).
enum PacerApi : uint32_t {
    kPacerApiDxgi = 1u << 0,      // Direct3D 10, 11 and 12 (IDXGISwapChain::Present / Present1).
    kPacerApiOpenGl = 1u << 1,    // wglSwapBuffers.
    kPacerApiVulkan = 1u << 2,    // vkQueuePresentKHR (loader export and the device's dispatch chain).
    kPacerApiD3D9 = 1u << 3,      // IDirect3DDevice9::Present, IDirect3DDevice9Ex::PresentEx, IDirect3DSwapChain9::Present.
};

enum class PacerState : int32_t {
    Loading = 0,     // DLL loaded, installing hooks.
    Ready = 1,       // Hooks in place.
    Failed = 2,      // No hook could be installed; `error` says why.
};

struct PacerBlock {
    uint32_t magic;
    uint32_t protocol;
    // Written by Flatline.exe.
    int32_t targetMilliFps;   // Cap in 1/1000 fps; 0 = pass frames through.
    int32_t pacingPoint;      // PacingPoint.
    int32_t ramp;             // 1: ramp rate changes (Flicker Guard).
    uint32_t appSequence;     // Bumped on every change.
    // Written by FlatlinePacer.dll.
    int32_t state;            // PacerState.
    uint32_t apis;            // PacerApi bits hooked.
    int32_t error;            // Win32 / MinHook / HRESULT code when Failed.
    uint32_t dllVersion;      // MAJOR * 10000 + MINOR * 100 (+ build within 0..99 is not tracked).
    uint64_t presents;        // Present calls seen (all swap chains).
    uint64_t pacedFrames;     // Frames released by the schedule.
    uint64_t lateFrames;      // Frames that arrived after their slot (schedule restarted).
    int64_t lastIntervalUs;   // Time between the last two released frames.
    int64_t appliedIntervalUs;// Interval in use (moves while ramping).
    int64_t avgWaitUs;        // Smoothed wait per frame.
    uint64_t heartbeatMs;     // GetTickCount64() of the last present.
    wchar_t lastHook[32];     // Name of the API that presented last ("DXGI Present", ...).
    // Upscaler seen inside the game (64-bit DLL only; DLSS through NGX, XeSS
    // for Direct3D 12). Older DLLs leave these at 0.
    uint32_t upscaler;        // PacerUpscaler.
    int32_t upscalerQuality;  // PacerQuality.
    uint32_t renderWidth;     // Size the game renders at, per frame.
    uint32_t renderHeight;
    uint32_t outputWidth;     // Size the upscaler outputs.
    uint32_t outputHeight;
    int32_t upscalerPreset;   // DLSS render preset hint: 0 default (driver's choice), 1 = A, 2 = B, ...
    uint32_t upscalerHooks;   // Bit 0: DLSS hooked, bit 1: XeSS hooked.
    uint64_t upscaleTickMs;   // GetTickCount64() of the last upscaler pass.

    // Motion clarity (1.24, DLL version 12400 and later; core/motion.h).
    // Written by Flatline.exe.
    int32_t motionMode;           // MotionMode.
    int32_t motionContentMilliHz; // Game frame rate to show, 1/1000 fps (BlackFrames, CrtBeam); 0 = half the refresh rate.
    int32_t motionGainMilli;      // Brightness 1/1000 (see MotionGain); 0 = default for the mode.
    int32_t motionGammaMilli;     // Display gamma for SDR, 1/1000 (2200 = 2.2); 0 = 2.2.
    int32_t motionCompare;        // 1: right half shows the game without motion clarity (same brightness).
    uint32_t motionSequence;      // Bumped on every change.
    // Written by FlatlinePacer.dll.
    int32_t motionState;          // MotionState.
    int32_t motionError;          // HRESULT or Win32 code when Failed.
    uint32_t motionApi;           // MotionApi in use.
    uint32_t motionFormat;        // The swap chain's format, in its API's numbering (DXGI_FORMAT, VkFormat, D3DFORMAT, GL).
    int32_t motionRatioMilli;     // Refreshes per game frame in use, 1/1000 (2400 = 2.4).
    int32_t motionRefreshMilliHz; // Refresh rate of the game's display, measured by the DLL.
    uint64_t motionFrames;        // Game frames shown with motion clarity.
    uint64_t motionSubframes;     // Refreshes presented for them (game frame + added ones).
    uint64_t motionLate;          // Game frames that came too late (a refresh was repeated).
    uint64_t motionPauses;        // Times motion clarity paused because the game fell behind.
    int32_t motionHdr;            // 1: the game draws in HDR (scRGB or HDR10).
    int32_t motionPeakNits;       // Display peak brightness used for HDR, nits.
    // Where each game frame starts among the presents Flatline measures: the QPC
    // time just before the DLL hands the game's own frame to Present. The presents
    // after it, up to the next start, are refreshes the DLL added. Entry i is at
    // motionStartQpc[i % kMotionStartRing]; motionStartCount counts all written.
    uint32_t motionStartCount;
    uint32_t motionSetup;         // Self-test details: Vulkan setup steps seen (bits, kVkStep* in motion_vulkan.cpp, and kMotionWay*).
    int64_t motionStartQpc[128];

    // The API the game itself presents with (1.29, DLL version 12900 and later): a
    // MotionApi value, kMotionApiD3D10 for Direct3D 10, 0 until the first frame.
    // Presents a graphics runtime or driver makes for another API underneath are
    // left out: NVIDIA shows Vulkan and OpenGL games through a DXGI swap chain
    // ("Layered on DXGI swapchain"), and DXVK presents DirectX games with Vulkan.
    uint32_t presentApi;
    // CRT beam scan (1.49, DLL version 14900 and later): core::CrtScan, written
    // by Flatline.exe (0, rolling, in older blocks and from older apps).
    int32_t motionCrtScan;

    // Bright-scene guard (1.33, DLL version 13300 and later): HDR black frames
    // and Pulsar-style keep the lit refresh within the display's full-screen
    // brightness (core::AblTargetCeiling). 0 while the guard isn't running.
    int32_t motionAblBudgetNits;  // The display's full-screen brightness used.
    int32_t motionAblLimitNits;   // Black frames: most light per refresh now; Pulsar: the lit refresh's peak now. 0: no limit needed.
    // Shorter present queue (1.33; from 1.60 core::RefreshHealth): refreshes kept queued
    // when the game is let go, 0 when the swap chain gives no timing (old pacing).
    int32_t motionQueueKeep;
    uint32_t motionAblReads;      // Bright-scene measurements read back (self-test check).

    // LCD image-retention guard (1.34, DLL version 13400 and later; core::LcdSaverPhase).
    int32_t motionLcd;            // Written by Flatline.exe: 1 = the display is an LCD, move the lit refresh now and then.
    int32_t motionLcdPhaseMilli;  // Written by the DLL: the light's shift now, 1/1000 refresh (0 when off).

    // Low latency pacing (1.39, DLL version 13900 and later; core/low_latency.h).
    // Written by Flatline.exe.
    int32_t gpuCut;               // 1: cut extra lag when the GPU is maxed out (Low latency only).
    // Written by FlatlinePacer.dll.
    int32_t gpuCutState;          // GpuCutState.
    int32_t leadUs;               // Low latency: how long before its slot the game starts a frame.
    int32_t gpuFrameUs;           // GPU time per frame, while the GPU is the bottleneck (0: not measured).
    int32_t gpuQueuedMilli;       // Frames waiting for the GPU when the game starts a frame, 1/1000, smoothed (-1: no fence).
    int32_t gpuCutWaitUs;         // Smoothed extra wait per frame the cut adds.
    uint64_t gpuCutFrames;        // Frames started just in time by the cut.

    // HDR status (1.41, DLL version 14100 and later; core/hdr.h). Written by
    // FlatlinePacer.dll for the game's DXGI swap chain (Direct3D 10, 11, 12),
    // checked about once a second. Zero for other APIs and older DLLs.
    int32_t hdrSignal;            // HdrSignal.
    int32_t hdrColorSpace;        // The game's last SetColorSpace1 (DXGI_COLOR_SPACE_TYPE), -1 = not seen.
    uint32_t hdrFormat;           // The swap chain's DXGI_FORMAT.
    int32_t hdrGuessed;           // 1: 10-bit with an unseen color space on an HDR display, assumed HDR10.
    int32_t hdrDisplayOn;         // 1: Windows HDR is on for the display the game is on. -1 (2.19): can't tell.
    // 1.50 (was reserved; written by the app, read by DLL 1.50 and later): the
    // peak set in the game's HDR menu for the HDR fixes' highlight fit; 0 = the
    // game has no peak setting (10,000 nits).
    int32_t hdrFixGamePeakNits;

    // HDR fixes for games with their own HDR (1.42, DLL version 14200 and later;
    // core/hdr_fix.h). Written by the app; the DLL applies them to HDR swap chains
    // (Direct3D 11, 12, Vulkan) and reports hdrFixState.
    int32_t hdrFixOn;             // 1: fix this game's HDR.
    int32_t hdrFixBlack;          // 1: gamma 2.2 shadows.
    int32_t hdrFixTargetNits;     // Highlights fitted under this; -1 = the display's peak, 0 = no fitting.
    int32_t hdrFixBrightnessPct;  // 50 to 200.
    int32_t hdrFixWhiteNits;      // Black floor reference white.
    int32_t hdrFixCompare;        // 1: left half shows the game unchanged.
    int32_t hdrFixState;          // HdrFixState, written by the DLL.
    // 1.49 (motion clarity, kept here so the block's layout doesn't change):
    // the scan value the DLL last gave the shader (core::MotionShaderScan), read
    // by the self-test. Written by the DLL.
    int32_t motionShaderScan;

    // SDR to HDR (1.43, DLL version 14300 and later; core/sdr_hdr.h). Written by
    // the app; the DLL turns an SDR Direct3D 11 or 12 game's swap chain into an HDR
    // (scRGB) one when the game creates or resizes it, and reports sdrHdrState.
    // Its hooks only go in while sdrHdrOn is 1 (the app signals the wake event).
    int32_t sdrHdrOn;             // 1: make this SDR game HDR.
    int32_t sdrHdrPeakNits;       // Brightest highlights, in nits.
    int32_t sdrHdrWhiteNits;      // SDR white (Windows' SDR content brightness), in nits.
    int32_t sdrHdrFullFrameNits;  // Bright-scene limit for the whole screen, in nits; 0 = no limit.
    int32_t sdrHdrSrgb;           // 1: decode with the sRGB curve instead of gamma 2.2.
    int32_t sdrHdrState;          // SdrHdrState, written by the DLL.
    int32_t sdrHdrReason;         // SdrHdrReason with kSdrHdrOff... states, written by the DLL.
    // 1.51 (was reserved; DLL 1.51 and later): core::SdrHdrHighlights, 1 Normal or
    // 2 Bright colors. Off (0) needs no DLL support: the app sends peak = white.
    int32_t sdrHdrHighlights;

    // NVIDIA driver low latency (1.57, DLL version 15700 and later;
    // core/driver_pacing.h). Older DLLs ignore driverPacing and leave the rest at 0.
    int32_t driverPacing;         // DriverPacingRequest, written by the app.
    int32_t driverPacingState;    // DriverPacingState, written by the DLL.
    int32_t driverIntervalUs;     // The driver's minimum frame interval now (0: none), written by the DLL.
    // 1.58 (was reserved, so the layout is the same; DLL 1.58 and later, 0 from
    // older ones): core::HdrMadeBy for the game's DXGI swap chain, with hdrSignal.
    int32_t hdrMadeBy;

    // Motion clarity paced by the display (1.60, DLL version 16000 and later;
    // core/refresh_pacing.h). A thread of Flatline's own presents one picture per
    // refresh in a window of its own over the game. All written by the DLL. The
    // older counters mean, from 1.60: motionSubframes pictures presented,
    // motionFrames game frames shown, motionLate cycles that showed the frame
    // before again (the game's frame wasn't there; no flash), motionPauses times
    // the strobing was held steady, motionQueueKeep pictures kept queued (2 or 3).
    uint64_t motionMissed;        // Refreshes the display repeated because Flatline's picture wasn't ready (these flicker).
    uint64_t motionDropped;       // Game frames left out because the game ran ahead of the scan.
    uint64_t motionOverlayChain;  // Flatline's own swap chain (its address): its presents are not the game's frames.
    int32_t motionHold;           // 1: held steady now (refreshes were missed): every refresh shows the picture, same brightness.
    int32_t motionSelfPaced;      // 1: the game keeps its own pace (slower than the scan); 0: Flatline times its frames.
    int32_t motionTimed;          // 1: the display reports when each picture was shown (misses are counted exactly).
    int32_t motionGateMicros;     // How long the game's last frame was held back, microseconds.

    // 1.63 (DLL 1.63 and later, 0 from older ones): why motion clarity is not
    // showing, for the Motion tab and the report. On the first real PC it never
    // started and nothing said why. All written by the DLL; none is reset when
    // motion clarity stops, so a report taken afterwards still tells.
    int32_t motionWait;           // MotionWait: why it is not showing right now (0 while it shows).
    uint32_t motionWaitSeen;      // One bit per MotionWait seen since the game started (1 << value).
    uint32_t motionShows;         // Times Flatline's window went up over the game.
    int32_t motionStep;           // MotionStep: the setup step that failed last (0: none failed).
    int32_t motionStepError;      // That step's error code (HRESULT or kMotionError*).
    uint32_t motionHave;          // kMotionHave* bits: what was there the last time no picture could be shown.
    uint64_t motionSubmits;       // Game frames handed to the presenter (copied for it).

    // 1.64 (DLL 1.64 and later): the lock check (core::RefreshLock). On the first
    // real PC the display did not hold the presenter and it strobed anyway.
    int32_t motionCheckOnly;      // 1: it measures only and shows the game's picture unchanged (from 1.98: motionMayStrobe is 0).
    int32_t motionLocked;         // 1: one picture per refresh is proven right now.
    uint64_t motionFast;          // Pictures the display did not hold (core::RefreshLock).
    uint64_t motionStatPresents;  // Presents and the refreshes they took, by the display's own count
    uint64_t motionStatRefreshes; // (DXGI frame statistics); equal when each picture got one refresh.
    uint64_t motionOwnWaits;      // Pictures after which the presenter waited for the next refresh itself.
    uint64_t motionVblankWaits;   // ... of those, by the display's own vblank signal (the rest by timer).
    uint32_t motionLockLosses;    // Times the proof was lost after it stood.
    int32_t motionPresentStatus;  // The last present result that wasn't plain success (0: none; for example "occluded").
    uint64_t motionPresentStatusCount;
    uint32_t motionTurnMicros;    // How long a picture's turn took on average over the last second, microseconds.
    uint32_t motionOwnPace;       // 1: the display does not hold pictures; the presenter waits for every refresh itself.

    // 1.68 (DLL 1.68 and later): where each picture landed, by the display's own
    // count (core::LandingCheck). Measure only. All written by the DLL.
    uint64_t motionLandPictures;  // Pictures the display counted.
    uint64_t motionLandOnTime;    // ... on the refresh right after the picture before.
    uint64_t motionLandShared;    // Pictures that went up on the same refresh as another.
    uint64_t motionLandRepeats;   // Refreshes that showed the picture before again.
    uint64_t motionLandSlips;     // Looks that found either.
    uint64_t motionLandLongest;   // Most pictures in a row on time.
    uint64_t motionPeriodSamples; // Vblanks one refresh apart, timed by the display.
    uint64_t motionPeriodOff;     // ... more than 2% off the display's period.
    uint32_t motionPeriodMinNanos, motionPeriodMaxNanos;
    uint64_t motionScreenSamples; // Pictures timed from the present call to the refresh they went up on.
    int32_t motionScreenMinMicros, motionScreenMaxMicros, motionScreenAvgMicros;
    int32_t motionLandReserved;
    // 1.72 (DLL 1.72 and later): of the refreshes more than 2% off, how many were
    // noise in the time stamps and how many really took longer or shorter
    // (core::LandingCheck); landing leaves out the looks right after the window went up.
    uint64_t motionPeriodNoise;
    uint64_t motionPeriodLong;
    uint64_t motionPeriodShort;
    // 1.75 (DLL 1.75 and later): of motionPeriodLong, those a whole number of
    // periods long (refreshes left out at a fixed refresh, not G-SYNC or VRR).
    uint64_t motionPeriodWhole;
    // 1.77 (DLL 1.77 and later): game frames timed from the hand-over to the refresh
    // they first went up on, and how long before the vblank pictures are handed
    // over (core::PresentLead; 0: right after it), with the late pictures that lengthened it.
    uint64_t motionAgeSamples;
    int32_t motionAgeMinMicros, motionAgeMaxMicros, motionAgeAvgMicros;
    int32_t motionLeadMicros;      // 0: the presenter doesn't wait for the vblank itself.
    uint32_t motionLeadLates;
    uint32_t motionLeadReserved;
    // 1.78 and 1.79: how Flatline's copied window presented (removed in 1.80). Kept so the
    // block keeps its size and layout for a game still running a 1.78 or 1.79 DLL.
    int32_t motionUnused178[2];
    // 1.81 (DLL 1.81 and later): how the DLL found the game's DXGI Present
    // (DxgiJoin), and the tool that wraps new swap chains when there is one
    // ("ReShade" or a file name). Written by the DLL.
    int32_t dxgiJoin;
    wchar_t dxgiWrapper[32];
    // 1.85 (DLL 1.85 and later): the sequence number of the overlay picture
    // (core/osd_share.h) motion clarity's picture shows in full; 0 while it shows
    // none (not running, no overlay, or the overlay doesn't fit inside it).
    // Flatline.exe hides its own overlay window while this is its latest picture or one before.
    uint32_t motionOsdShown;
    uint32_t motionOsdReserved;
    // 1.89 (DLL 1.89 and later): the proof nothing strobes without (core::StrobeGuard).
    int32_t motionProofState;      // core::StrobeProof
    int32_t motionProofLast;       // core::StrobeFault: why the last check failed.
    uint32_t motionProofFailures;  // Times a picture failed after the proof stood.
    uint32_t motionProofs;         // Times the proof was reached.
    uint32_t motionProofClean;     // Seconds without a failed check,
    uint32_t motionProofNeeded;    // ... of the seconds the proof takes now.
    uint32_t motionStandby;        // 1: a steady picture waits behind the one on screen, for a PC that stops for a moment.
    uint32_t motionStandbyReserved;

    // The load-based cap (1.90, DLL version 19000 and later; core/load_cap.h).
    int32_t loadCapLowMilliFps;   // The lowest cap, 1/1000 fps; 0 = off (targetMilliFps holds). Written by the app.
    int32_t loadCapState;         // LoadCapState. This and the rest are written by the DLL.
    int32_t loadCapNowMilliFps;   // The cap in force (gliding on the way up), 1/1000 fps; 0 while off.
    int32_t loadCapWorkUs;        // Measured frame work: start to the GPU's finish (90th percentile), microseconds; 0 = not known yet.
    uint32_t loadCapDrops;        // Times the cap stepped down and up since the game started.
    uint32_t loadCapRaises;
    uint64_t loadCapFrames;       // Frames watched, and those not finished in time.
    uint64_t loadCapMissed;

    // 1.97 (DLL 1.97 and later): steady motion (MotionMode::Steady; core/steady_motion.h).
    uint64_t steadyAdvanced;      // Pictures shown moved on to their own moment.
    uint64_t steadyRepeats;       // Game frames that repeated the one before,
    uint64_t steadyCuts;          // and that didn't continue it (a cut, a flash) (before 2.00 also steadyTorn): shown as they are.
    uint32_t steadyCompareMicros; // What the graphics card needs for each game frame,
    uint32_t steadyShowMicros;    // and for each refresh, microseconds; 0: not measured yet.
    int32_t steadyAdvanceMilli;   // How far the last picture was moved on, 1/1000 game frame.
    // Black frames and CRT beam at any frame rate (1.97): the strobing keeps its own time, the game is never held for it,
    // and each picture shown is moved on to its refresh, as in steady motion. 0: the game is held to motionContentMilliHz.
    int32_t motionAnyRate;
    // 1.98 (DLL 1.98 and later): written by the app. 1: black frames and CRT beam may strobe in this game once the proof stands
    // (core::MotionStrobeAllowed: the Experimental build, its flicker warning accepted). 0, and with any other app: they only measure.
    int32_t motionMayStrobe;
    int32_t motionStrobing;       // Written by the DLL: 1 while it strobes.
    uint32_t motionAppBeat;       // The app counts it up while it runs. Standing still (core::AppWatch): no strobing, as nothing could turn it off.
    uint32_t motionReserved198;

    // 2.00 (DLL 2.00 and later).
    uint64_t steadyTorn;          // Game frames whose motion wasn't clear after a hitch: shown as they are.
    uint64_t steadyLate;          // Steady motion's pictures that came too late for their refresh (core::SteadyPace).
    uint64_t motionLandMillis;    // How long motionLandPictures were on the screen.

    // 2.12 (DLL 2.12 and later), for the report: the mode DLSS was given (PacerQuality), which upscalerQuality
    // leaves aside when it doesn't match the size (ShownDlssQuality), and 1 when a mod turned the game's FSR into DLSS.
    int32_t upscalerGivenQuality;
    uint32_t upscalerTranslated;

    // 2.16 (DLL 2.16 and later), tests only (FLATLINE_TEST_HDR): 1: SDR to HDR takes the game's display for one in HDR.
    int32_t testHdrDisplay;
    // 2.17 (was reserved): the app counts it up when it changes motionMode. After a check that couldn't pass
    // (MotionCheckEnded) only that starts a new one, however many other settings change.
    uint32_t motionPicks;

    // 2.19 (DLL 2.19 and later), SDR to HDR.
    int32_t sdrHdrColors;         // The Colors slider, percent (core::SdrHdrColors); 0 or 100: as the game drew them. Written by the app.
    uint32_t sdrHdrSeen;          // For the report, written by the DLL: 1: in the game before its first swap chain; the game's
                                  // swap chain when it was looked at: format << 8, swap effect << 16.

    // 2.24 (DLL 2.24 and later), Hide tearing (core/tear_hide.h). Written by the app:
    int32_t tearHide;             // core::TearHideWay.
    int32_t tearCapMilliFps;      // The game gets the highest even share of the refreshes up to this; 0: every refresh.
    int32_t tearMoveMilli;        // Moves the tear line, in 1/1000 of a refresh, down for more than 0.
    int32_t testScreenMilliHz;    // Tests only: a made-up display with this refresh rate; below 0: one that follows the game.
    // Written by the DLL:
    int32_t tearState;            // core::TearHideState.
    int32_t tearRateMilliFps;     // The rate the game is held to now (0: the cap's own).
    int32_t tearScreenMilliHz;    // The display's refresh rate.
    int32_t tearBeforeUs;         // Frames are handed over this long before their refresh.
    uint32_t tearFrames;
    uint32_t tearRepeats;         // Times a frame missed its refresh.
    uint32_t tearDrains;          // Times a waiting frame was taken out of line.
    uint32_t tearWaiting;         // Frames waiting in line now.
};

// How FlatlinePacer.dll found a DXGI game's Present (PacerBlock::dxgiJoin, 1.81).
enum DxgiJoin : int32_t {
    kDxgiJoinProbe = 0,     // Through a throwaway device and swap chain (or not a DXGI game).
    kDxgiJoinWaiting = 1,   // Another tool wraps new swap chains (ReShade, Luma): no throwaway one; waiting for the game to make one.
    kDxgiJoinFound = 2,     // ... and the game made one: its Present is hooked.
};

// FlatlinePacer.dll's wake event (1.43): "<prefix><process id>", set by the app
// after it changes sdrHdrOn, so hooks go in without waiting for a DLL load.
constexpr const wchar_t* kPacerWakePrefix = L"Local\\FlatlinePacerWake.";

// 2.16: "<prefix><process id>" exists while the app loads the DLL into a game that starts with SDR to HDR on. The DLL
// then turns sdrHdrOn on by itself, before its first hooks: the app can only write to the block once the DLL has made it.
constexpr const wchar_t* kPacerHdrPrefix = L"Local\\FlatlinePacerHdr.";
// 2.22: the same for driverPacing, which a Vulkan game's device is made for.
constexpr const wchar_t* kPacerNvidiaPrefix = L"Local\\FlatlinePacerNvidia.";
// 2.26: and for tearHide (whole frames), which a Vulkan game's swap chain and a Direct3D 9 game's device are made for.
constexpr const wchar_t* kPacerTearPrefix = L"Local\\FlatlinePacerTear.";

// What FlatlinePacer.dll does with SDR to HDR (PacerBlock::sdrHdrState).
enum SdrHdrState : int32_t {
    kSdrHdrOff = 0,
    kSdrHdrRunning = 1,        // The game's swap chain is HDR now.
    kSdrHdrWaiting = 2,        // On, no swap chain made or resized since: restart the game.
    kSdrHdrNativeHdr = 3,      // The game has its own HDR on: nothing to convert (use the fixes for HDR games).
    kSdrHdrUnsupported = 4,    // Not Direct3D 11 or 12, or a swap chain this can't convert; see sdrHdrReason.
    kSdrHdrBlocked = 5,        // Off because of another tool in the game; see sdrHdrReason.
    kSdrHdrDisplaySdr = 6,     // Windows HDR is off on the game's display. A game joined as it started turns HDR by itself once it is on (2.19).
    kSdrHdrFailed = 7,
};

enum SdrHdrReason : int32_t {
    kSdrHdrReasonNone = 0,
    kSdrHdrReasonApi = 1,              // Not Direct3D 11 or 12.
    kSdrHdrReasonFormat = 2,           // Not an 8-bit swap chain (a 10-bit one may be HDR), multisampled, or GDI-compatible.
    kSdrHdrReasonComposition = 3,      // A composition swap chain (blended with the desktop).
    kSdrHdrReasonFrameGeneration = 4,  // DLSS Frame Generation is loaded.
    kSdrHdrReasonSpecialK = 5,
    kSdrHdrReasonHdrMod = 6,           // RenoDX, Luma or the AutoHDR add-on.
    kSdrHdrReasonVkd3d = 7,            // Direct3D 12 on Vulkan (vkd3d-proton).
    kSdrHdrReasonDxvk = 8,             // Direct3D 11 on Vulkan (DXVK).
    kSdrHdrReasonPhosphor = 9,         // 1.58: Phosphor's HDR switch makes this swap chain HDR.
    kSdrHdrReasonWrapper = 10,         // 1.81: ReShade (or another tool) wraps new swap chains: no throwaway one is made to set up.
    kSdrHdrReasonFullscreen = 11,      // 2.21: a DirectX 9 game in exclusive fullscreen: no other window can show over it.
};

// What FlatlinePacer.dll does with the HDR fixes (PacerBlock::hdrFixState).
enum HdrFixState : int32_t {
    kHdrFixOff = 0,
    kHdrFixRunning = 1,
    kHdrFixWaitingForHdr = 2,   // The game sends SDR: nothing to fix.
    kHdrFixUnsupported = 3,     // An API or swap chain the fixes don't cover (DX9, OpenGL).
    kHdrFixFailed = 4,
    kHdrFixLateLoad = 5,        // Vulkan: Flatline joined after the game made its swap chain (restart the game).
    kHdrFixMadeHdr = 6,         // 1.58: the HDR is Flatline's SDR to HDR or Phosphor's (hdrMadeBy), which already map to the display: left alone.
};

// What the GPU lag cut is doing (PacerBlock::gpuCutState).
enum class GpuCutState : int32_t {
    Off = 0,          // Not Low latency, turned off, or no frame yet.
    NoFence = 1,      // The game can't be asked when the GPU is done (older OpenGL).
    Ready = 2,        // On, and the GPU keeps up: nothing to cut.
    Cutting = 3,      // The GPU is the bottleneck: frames start just in time.
    LateLoad = 4,     // Vulkan: Flatline joined after the game set up its graphics. Works from the next start (joinAtStart).
};

constexpr uint32_t kMotionStartRing = 128;
// 1.60: FlatlinePacer.dll versions from here on show motion clarity from Flatline's
// own thread, paced by the display. Older ones are never asked for it.
constexpr uint32_t kMotionPresenterDll = 16000;
// 1.63: from here on the DLL also says why motion clarity is not showing (motionWait, motionStep).
constexpr uint32_t kMotionReasonsDll = 16300;
// 1.64: from here on the DLL proves that the display holds each picture for one refresh before anything may strobe (motionLocked ...).
constexpr uint32_t kMotionLockDll = 16400;
// 1.68: from here on the DLL also says where each picture landed (motionLand*, motionPeriod*, motionScreen*).
constexpr uint32_t kMotionLandingDll = 16800;
// 1.72: from here on the DLL tells refreshes that really took longer from noise in the time stamps (motionPeriodNoise ...).
constexpr uint32_t kMotionPeriodDll = 17200;
// 1.75: from here on the DLL also counts long refreshes that are whole multiples (motionPeriodWhole).
constexpr uint32_t kMotionWholeDll = 17500;
// 1.77: from here on the DLL presents late in the refresh and times game frames to the screen (motionAge*, motionLead*).
constexpr uint32_t kMotionLatchDll = 17700;
// 1.85: from here on the DLL draws Flatline's overlay inside motion clarity's picture (core/osd_share.h, motionOsdShown).
constexpr uint32_t kMotionOsdDll = 18500;
// 1.89: from here on the DLL proves every refresh by the display's own numbers (core/strobe_guard.h, motionProof*).
constexpr uint32_t kMotionProofDll = 18900;
constexpr uint32_t kMotionSteadyDll = 19700;   // MotionMode::Steady.
constexpr uint32_t kMotionStrobeDll = 19800;   // From here on the app decides if a game may strobe (motionMayStrobe).

constexpr uint32_t kMotionPaceDll = 20000;     // SteadyPace: steadyTorn, steadyLate, motionLandMillis.

// Motion clarity modes. 1 to 3 show each game frame for part of the time
// and black (or a fading scan) for the rest, as a CRT or NVIDIA's G-SYNC Pulsar
// backlight does, so the eye stops smearing moving objects across the frame.
enum class MotionMode : int32_t {
    Off = 0,
    BlackFrames = 1,  // Black frame insertion: the frame on the first refresh, black on the others. Fixed refresh.
    CrtBeam = 2,      // CRT beam simulation (Blur Busters / Timothy Lottes, MIT): a rolling scan with phosphor fade.
    Pulsar = 3,       // Black frames with G-SYNC: one refresh lit, then black until the next game frame (variable rate).
    Steady = 4,       // 1.97: a new picture on every refresh, moved on from the game's newest frame (core/steady_motion.h). Nothing is darkened.
    Display = 5,      // 1.99: with the display's own strobing (core/display_strobe.h). The app's word only: the DLL is told Steady or Off.
};

enum class MotionState : int32_t {
    Off = 0,          // Mode Off, or no frame yet.
    Running = 1,
    Paused = 2,       // 1.60: ready, but not showing (the game's window isn't in front, or it draws nothing); frames pass through unchanged.
    Unsupported = 3,  // The game's API or setup isn't supported; `motionError` may say why (kMotionError*).
    Failed = 4,       // Setup failed; `motionError` says why.
    Checking = 5,     // 1.64: shows the game's picture unchanged over the game and measures the lock; nothing is strobed. The regular limiter paces the game.
};

// 1.63: why motion clarity is ready but not showing (PacerBlock::motionWait).
enum class MotionWait : int32_t {
    None = 0,          // It shows (or the mode is off).
    Starting = 1,      // Flatline's presenter is starting.
    OtherApp = 2,      // Another app's window is in front.
    OtherWindow = 3,   // A window of the game is in front, but not the one it draws its frames in.
    NotDrawing = 4,    // The game presented no frame for half a second.
    Hidden = 5,        // The game's window is hidden or minimized.
    NoSize = 6,        // The game's window has no size yet.
    FirstFrame = 7,    // In front and drawing: waiting for the first copied frame to show.
};

// 1.63: what the presenter had the last time it could show no picture
// (PacerBlock::motionHave), in the order a first frame needs them.
enum MotionHave : uint32_t {
    kMotionHaveImages = 1,      // The images shared with the game exist.
    kMotionHaveSwapChain = 2,   // The presenter's own swap chain is ready.
    kMotionHaveFrame = 4,       // The game handed a frame over.
    kMotionHaveFence = 8,       // The game's device tells when a copy is finished (a shared fence).
    kMotionHaveCopy = 16,       // At least one copy is finished.
    kMotionHaveAll = 31,
};

// 1.63: the setup steps of the display-paced presenter (PacerBlock::motionStep
// names the one that failed). In the order they happen.
enum class MotionStep : int32_t {
    None = 0,
    Mode = 1,          // The mode asked for isn't one the presenter has.
    Fullscreen = 2,    // Exclusive fullscreen.
    GameFormat = 3,    // The game's frames: pixel format or anti-aliasing.
    GameDevice = 4,    // Reading frames on the game's graphics device.
    Thread = 5,        // Starting Flatline's presenter thread.
    OwnDevice = 6,     // The presenter's own graphics device and shaders.
    OwnWindow = 7,     // The presenter's window.
    SharedImages = 8,  // Making the images both devices use.
    OpenImages = 9,    // Opening those images on the game's device.
    CopyFrame = 10,    // Copying a game frame into one.
    OwnSwapChain = 11, // The presenter's swap chain on its window.
    PresentPicture = 12, // Showing a picture.
};

// PacerBlock::motionSetup (2.24): how a Vulkan game's frames come to Flatline.
constexpr uint32_t kMotionWayShared = 1u << 6;   // Straight on the graphics card.
constexpr uint32_t kMotionWayMemory = 1u << 7;   // Through the PC's memory.

enum MotionApi : uint32_t {
    kMotionApiNone = 0,
    kMotionApiD3D9 = 9,       // 1.25.
    kMotionApiD3D10 = 10,     // 1.29. Motion clarity has no Direct3D 10 engine.
    kMotionApiD3D11 = 11,
    kMotionApiD3D12 = 12,
    kMotionApiVulkan = 20,    // 1.25.
    kMotionApiOpenGl = 30,    // 1.25.
};

// Reasons for MotionState::Unsupported (motionError), besides API error codes (1.25).
enum MotionError : int32_t {
    kMotionErrorLateLoad = 0x464C0001,    // Vulkan: Flatline joined after the game set up its graphics. Restart the game.
    kMotionErrorNoVsync = 0x464C0002,     // The game's swap chain can't wait for V-SYNC (Vulkan mailbox or immediate). Restart the game.
    kMotionErrorQueue = 0x464C0003,       // Vulkan: the game presents from a queue Flatline can't draw on.
    kMotionErrorFormat = 0x464C0004,      // The swap chain's pixel format isn't supported.
    kMotionErrorSwapUsage = 0x464C0005,   // Vulkan: the swap chain images can't be copied or cleared. Restart the game.
    // 1.60 (motion clarity paced by the display):
    kMotionErrorApi = 0x464C0006,         // Not Direct3D 11, 12 or Vulkan (Direct3D 9 and 10, OpenGL: not yet).
    kMotionErrorFullscreen = 0x464C0007,  // Exclusive fullscreen: Flatline's window can't show over it. Use borderless or windowed.
    kMotionErrorSharing = 0x464C0008,     // The graphics driver can't share the game's frames with Flatline's presenter.
    kMotionErrorSlow = 0x464C0009,        // Steady motion: the graphics card can't draw the pictures in time beside the game.
    // 2.17, black frames and CRT beam: the check of the display ended without a result to strobe on (core::StrobeGuard).
    kMotionErrorUnsteady = 0x464C000A,    // Refreshes keep getting missed or change their length.
    kMotionErrorNoTiming = 0x464C000B,    // The display doesn't report when it shows each picture.
    kMotionErrorNoStandby = 0x464C000C,   // No steady picture can wait behind each one.
    kMotionErrorMisses = 0x464C000D,      // It strobed and missed a refresh three times: off until the game restarts.
};
constexpr bool MotionCheckEnded(int32_t error) {
    return error == kMotionErrorUnsteady || error == kMotionErrorNoTiming || error == kMotionErrorNoStandby || error == kMotionErrorMisses;
}

// 2.23: motion clarity can't run in this game however often it is tried. Not exclusive fullscreen, a late join, a slow
// card or a check of the display that ended: the player can change those, or the next run may go better.
constexpr bool MotionCantRunInGame(MotionState state, int32_t error) {
    return state == MotionState::Unsupported && (error == kMotionErrorApi || error == kMotionErrorQueue || error == kMotionErrorFormat || error == kMotionErrorSharing);
}

enum PacerUpscaler : uint32_t {
    kPacerUpscalerNone = 0,
    kPacerUpscalerDlss = 1,       // DLSS Super Resolution.
    kPacerUpscalerDlssRr = 2,     // DLSS Ray Reconstruction.
    kPacerUpscalerXess = 3,
};

// The game's quality mode, from DLSS's PerfQualityValue or XeSS's quality setting.
enum PacerQuality : int32_t {
    kPacerQualityUnknown = 0,
    kPacerQualityNative = 1,      // DLAA, XeSS Native AA.
    kPacerQualityUltraQualityPlus = 2,
    kPacerQualityUltraQuality = 3,
    kPacerQualityQuality = 4,
    kPacerQualityBalanced = 5,
    kPacerQualityPerformance = 6,
    kPacerQualityUltraPerformance = 7,
};

constexpr int32_t PacerQualityFromNgx(int32_t value) {
    switch (value) {
    case 0: return kPacerQualityPerformance;       // MaxPerf
    case 1: return kPacerQualityBalanced;
    case 2: return kPacerQualityQuality;           // MaxQuality
    case 3: return kPacerQualityUltraPerformance;
    case 4: return kPacerQualityUltraQuality;
    case 5: return kPacerQualityNative;            // DLAA
    default: return kPacerQualityUnknown;
    }
}

// The mode that fits the size: DLSS and FSR 2 name theirs by the scale per axis (1.5, 1.7, 2 and 3).
// Unknown without both sizes.
constexpr int32_t PacerQualityFromSize(uint32_t renderWidth, uint32_t outputWidth) {
    if (!renderWidth || !outputWidth) return kPacerQualityUnknown;
    const uint64_t scale = static_cast<uint64_t>(outputWidth) * 100 / renderWidth;
    if (scale < 105) return kPacerQualityNative;
    if (scale < 140) return kPacerQualityUltraQuality;
    if (scale < 160) return kPacerQualityQuality;
    if (scale < 185) return kPacerQualityBalanced;
    if (scale < 250) return kPacerQualityPerformance;
    return kPacerQualityUltraPerformance;
}

// The mode to show for DLSS. A game's own word counts, as its size may move within a mode (dynamic resolution).
// Two cases go by the size: a mod that turns FSR into DLSS makes the mode up (OptiScaler before 0.9.5 can give Ultra
// Performance for every size); and Ultra Performance has one fixed size, so any other size disproves it.
constexpr int32_t ShownDlssQuality(int32_t given, bool translated, uint32_t renderWidth, uint32_t outputWidth) {
    const int32_t bySize = PacerQualityFromSize(renderWidth, outputWidth);
    if (bySize == kPacerQualityUnknown) return given;
    return translated || given == kPacerQualityUltraPerformance ? bySize : given;
}

// DLSS's preset hint as the game set it: a letter (1 = A) or 0xFFFFFF, "Latest"; anything else is the default.
constexpr int32_t DlssPresetHint(uint32_t value) {
    return value <= 26 || value == 0xFFFFFF ? static_cast<int32_t>(value) : 0;
}

constexpr int32_t PacerQualityFromXess(int32_t value) {
    switch (value) {
    case 100: return kPacerQualityUltraPerformance;
    case 101: return kPacerQualityPerformance;
    case 102: return kPacerQualityBalanced;
    case 103: return kPacerQualityQuality;
    case 104: return kPacerQualityUltraQuality;
    case 105: return kPacerQualityUltraQualityPlus;
    case 106: return kPacerQualityNative;
    default: return kPacerQualityUnknown;
    }
}

// Layout checks for the Windows build (wchar_t is 2 bytes there; the Linux unit
// tests only use the motion fields' names).
#if defined(_WIN32)
static_assert(sizeof(PacerBlock) % 8 == 0, "PacerBlock layout must stay 8-byte aligned");
// The 32-bit and 64-bit DLLs share this block with the 64-bit app: same offsets in both.
static_assert(offsetof(PacerBlock, presents) == 40, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, lastHook) == 96, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, upscaler) == 160, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, upscaleTickMs) == 192, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, motionMode) == 200, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, motionFrames) == 248, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, motionPeakNits) == 284, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, motionStartQpc) == 296, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, presentApi) == 1320, "PacerBlock layout changed");
static_assert(offsetof(PacerBlock, motionCrtScan) == 1324, "PacerBlock layout changed");   // 1.49, was reserved.
static_assert(offsetof(PacerBlock, motionShaderScan) == offsetof(PacerBlock, hdrFixState) + 4, "PacerBlock layout changed");   // 1.49, was reserved.
static_assert(offsetof(PacerBlock, hdrFixGamePeakNits) == offsetof(PacerBlock, hdrDisplayOn) + 4, "PacerBlock layout changed");   // 1.50, was reserved.
static_assert(sizeof(PacerBlock) <= 4096, "PacerBlock must fit one page (older DLLs map the same page)");
#endif

} // namespace spikebuster::core
