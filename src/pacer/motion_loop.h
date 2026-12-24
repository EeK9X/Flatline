// FlatlinePacer.dll: what motion clarity and the fixes for HDR games share.
//
// Motion clarity (1.60): each game frame is shown on more than one refresh
// (black, or a step of the CRT beam scan, see motion_shader.h). A thread of
// Flatline's own presents one picture per refresh, on the display's clock, in a
// window of its own over the game (motion_presenter.h); the game's present call
// only hands its finished frame over. Direct3D 11 and 12.
//
// The fixes for HDR games (1.42) are drawn into the game's own frame by a
// Target (motion_dxgi.cpp, motion_vulkan.cpp) through GradeFrame.
//
// Up to 1.55 the Targets also presented the added refreshes from the game's
// thread (RunFrame). A late game frame then left a dark or partly scanned
// refresh on screen, so that is gone; Vulkan, Direct3D 9 and OpenGL report
// "not supported" until they get a presenter of the new kind.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>

#include "core/pacer_protocol.h"

struct IDXGIFactory1;

namespace flatline::motion {

struct Host {
    spikebuster::core::PacerBlock* block = nullptr;
    int64_t qpcFrequency = 10'000'000;
    void (*waitUntil)(int64_t qpcDeadline) = nullptr;
};

void Init(const Host& host);
const Host& HostInfo();
int64_t Qpc();

// A motion clarity mode is on (the app asked for one).
bool Enabled();
// 1.42 fixes for HDR games are on for this game (the app asked).
bool HdrFixWanted();
// The game's own pacing (Flatline's cap) should run around this frame: motion
// clarity is off, waiting or unsupported. While it runs, it times the game's
// frames itself (core::DisplayPacedMotion).
bool GamePacing();
// Writes motion clarity's state (and the error for Unsupported and Failed).
void SetState(spikebuster::core::MotionState state, int32_t error = 0);

// A present that no engine handles while a mode is on (an API or setup that
// isn't supported): says so in the block unless an engine is running.
void NoteUnsupported(uint32_t api = spikebuster::core::kMotionApiNone, int32_t error = 0);

// Shader parameters, as in motion_shader.h's constants (24 floats, all APIs).
struct Params {
    float ratio, windowStart, gain, gamma, encoding, peakScale, splitX, scan, srgbView, boost, hold;
    float ceiling;   // 1.33: most light per refresh, fraction of peak (0 = no limit). HLSL and Vulkan shaders.
    float phase;     // 1.34 LCD image-retention guard: each frame's light starts this many refreshes later (0..1).
    // 1.42 fixes for HDR games (core/hdr_fix.h): on, black floor, its white and
    // the fit's target (fractions of the display's peak), brightness, the peak in nits.
    float hdrFix, fixBlack, fixWhite, fixGain, fixTarget, peakNits;
    float gradeOnly;   // 1: only the HDR fixes on the game's frame (motion clarity off).
    // 1.50: the highlight fit's curve, worked out once per frame on the CPU: PQ of
    // the game's peak (after brightness), the display target and the knee as
    // fractions of it (core/hdr_fix.h Bt2390).
    float fixSourcePq, fixMaxLum, fixKnee;
    float soft;        // 1.89: share of the steady picture mixed into the strobed one (Direct3D 11 presenter only). 96 bytes in all.
};
static_assert(sizeof(Params) == 96, "Params must match the shaders' constants");

// One API's way of drawing and showing refreshes on the game's window.
class Target {
public:
    virtual ~Target() = default;
    // Refresh `index` of this game frame. 0: the game's frame is in the current
    // image. Above 0: get the next image to draw into. False: stop (error set
    // when it is a failure rather than a skipped refresh).
    virtual bool Begin(int index) = 0;
    // The shader modes can run (black frames only need Clear). False: say why in error.
    virtual bool CanDraw() { return true; }
    // Copies the game's frame (the current image) into ring slot 0, 1 or 2.
    virtual void CopyFrame(int slot) = 0;
    // Draws this refresh from the ring (frames c, c-1, c-2 in slots[0..2]).
    virtual void Draw(const Params& params, const int slots[3]) = 0;
    virtual void Clear() = 0;
    // Self-test only (FLATLINE_MOTION_CAPTURE): saves the current image as a BMP.
    virtual void CaptureRefresh(const wchar_t* path) { (void)path; }
    // Shows the current image on the next refresh, with V-SYNC. False: don't
    // present more refreshes this frame (the one asked for was presented).
    virtual bool Present(int index) = 0;
    virtual void EndFrame() {}
    // 1.33 bright-scene guard: measures frame c (ring slot `slot`) as the lit
    // refresh shows it and, when an earlier frame's result is ready, writes its
    // histogram (2 x core::kAblBins floats) to `bins` and returns true. Never waits.
    virtual bool Measure(const Params& params, int slot, float* bins) { (void)params; (void)slot; (void)bins; return false; }
    // 1.33 shorter queue: when the refresh on screen started (QPC) and how many
    // presents are queued behind it. False: the swap chain can't tell.
    virtual bool QueueTiming(int64_t& shownQpc, int& queued) { (void)shownQpc; (void)queued; return false; }
    // Paused: presents the game's frame the way the game asked.
    virtual void PassThrough() = 0;
    // 1.42: GradeFrame must present the frame itself (drawing is submitted with the present).
    virtual bool GradePresentsItself() const { return false; }

    uint32_t api = spikebuster::core::kMotionApiNone;
    uint32_t format = 0;          // The API's own format number (for the app's details).
    uint32_t width = 0, height = 0;
    bool srgbView = false;        // The render target encodes sRGB itself: write linear light.
    int encoding = 0;             // 0 SDR gamma, 1 scRGB, 2 HDR10 PQ.
    double peakNits = 0;          // HDR: the display's peak brightness.
    double fullFrameNits = 0;     // HDR: the display's full-screen brightness (Windows' MaxFullFrameLuminance), 0 unknown.
    HWND window = nullptr;
    int32_t error = 0;            // Begin's failure, an HRESULT or VkResult.
    bool errorUnsupported = false;// The failure means "not supported here", not a crash.
    // 1.42: ring slots the next Begin needs (1: the fixes for HDR games only, 3:
    // motion clarity). D3D11/12 keep the larger ring once made; Vulkan always has 3.
    int ringSlots = 3;
};

// 1.42 fixes for HDR games: fills their part of the shader's parameters from the
// block (`encoding` as in Target, 0 = SDR: nothing to fix).
void FillHdrFix(Params& params, int encoding, double peakNits);
// Self-test only: FLATLINE_MOTION_CAPTURE=<folder>|<count>[|nohold][|check][|nosync][|lock]
// is set (the presenter then saves that many refreshes in a row as small BMPs).
// Only in the build's own test game (Flatline.exe --motion-selftest-run): in any
// other process the variable is ignored.
constexpr uint32_t kCaptureNoHold = 1;   // Pixel runs: repeated refreshes and an unproven lock don't stop the strobing.
constexpr uint32_t kCaptureCheck = 2;    // 1.64: run as a released build does (check only, see CheckOnly).
constexpr uint32_t kCaptureNoSync = 4;   // 1.64: the display doesn't hold the presenter (it presents without waiting), as on the first real PC.
constexpr uint32_t kCaptureLock = 8;     // 1.64: strobe only with the proof (core::RefreshLock), as a game would; the other runs test the strobing itself.
constexpr uint32_t kCaptureStandby = 16; // 1.89: this thread sets the pace and keeps a steady picture in waiting, though the build machine's display holds it and reports no timing.
constexpr uint32_t kCaptureFreeze = 32;  // 1.89: this thread stops for 400 ms now and then, as on a PC that freezes.
constexpr uint32_t kCaptureEase = 128;   // 1.89: strobing starts gently, as in a game; the other runs strobe fully at once.
constexpr uint32_t kCaptureBare = 64;    // 1.89: ... without the steady picture: shows that the test would see the difference.
constexpr uint32_t kCaptureWaits = 256;  // 2.00: steady motion as on a display that waits for pictures (G-SYNC or VRR, core::SteadyPace): the build machine has none.
bool CaptureConfig(wchar_t* folder, size_t size, int& count, uint32_t* flags = nullptr);
// 1.64: it only measures here (1.98: the app hasn't said that it may strobe): the game's
// picture is shown unchanged, the game isn't timed to the scan and its own
// present keeps its V-SYNC setting. The build's own test game decides for itself.
bool CheckOnly();

// Vulkan, Direct3D 9 and OpenGL: reports that motion clarity doesn't run on
// this API yet (1.60). Always false: present the game's frame as usual.
bool RunFrame(void* key, Target& target);
// 1.42: applies the fixes for HDR games to the game's frame in the current
// image (motion clarity off or paused). Drawn: the caller presents the frame as
// the game asked. Presented: the Target presented it (Vulkan; result in the
// Target). None: nothing drawn (the game sends SDR, or the API can't draw).
enum class GradeResult { None, Drawn, Presented };
GradeResult GradeFrame(Target& t);
// Reports what the fixes do (core::HdrFixState) in the block.
void WriteHdrFixState(int32_t state);
// RunFrame gave up on this swap chain (its Target couldn't draw): drop the Target.
bool Failed(void* key);
// Records a Target that couldn't be created for this swap chain.
void Fail(void* key, uint32_t api, int32_t error, bool unsupported);
// The mode went off, or the swap chain is gone: forget its state.
void Reset();
// The swap chain RunFrame is working on (nullptr when none).
void* ActiveKey();

// Exact refresh rate of the display a window is on, 0 when unknown.
double RefreshForWindow(HWND window);
// The display's peak brightness in nits (DXGI's output data for the window's
// monitor), 0 when unknown. Only for HDR swap chains. 1.58: `factory` is a
// current DXGI factory to read through (a new one is made when null); a
// factory made before Windows HDR changed still reports the old state.
double PeakNitsForWindow(HWND window, bool* hdrOutput = nullptr, double* fullFrameNits = nullptr, IDXGIFactory1* factory = nullptr);
// 1.58: a new DXGI factory (dxgi.dll loaded here when needed), or null.
IDXGIFactory1* NewDxgiFactory();

// Self-test captures: writes 8-bit BGRA or RGBA rows as a small BMP.
void WriteBmp(const wchar_t* path, const uint8_t* data, uint32_t pitch, uint32_t width, uint32_t height, bool bgra, bool bottomUp = false);

} // namespace flatline::motion
