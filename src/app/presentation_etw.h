#pragma once

#include <windows.h>
#include <string>
#include <vector>

#include "../core/frame_analysis.h"
#include "../core/frame_gen.h"
#include "../core/latency.h"
#include "../core/trace_loss.h"

namespace spikebuster {

enum class EtwCollectorState { Stopped, Starting, Running, AccessDenied, Failed };

struct EtwPresentationValues {
    EtwCollectorState state{EtwCollectorState::Stopped};
    DWORD errorCode{};
    std::wstring runtime;
    std::wstring presentationModel;
    int presentWidth{};
    int presentHeight{};
    bool presentMeasured{};
    bool mpoActive{};
    bool mpoReported{};
    bool allowsTearing{};
    bool fresh{};
    // 1.75: Flatline's own motion clarity swap chain in the game (SetPresentationEtwOwnChain)
    // is left out of the values above and has its present mode here (empty: not seen).
    std::wstring ownModel;
};

bool StartPresentationEtw();
void StopPresentationEtw();
void SetPresentationEtwTarget(DWORD processId);
EtwPresentationValues ReadPresentationEtw();
// 1.75: the swap chain of Flatline's motion clarity window in the target (0: none).
// Its presents would otherwise decide the game's presentation model (it presents
// twice as often as a 60 fps game).
void SetPresentationEtwOwnChain(uint64_t swapChain);
// 2.02: a program that shows the target's frames with more in between (Lossless Scaling; 0: none).
// Its presents come as EtwFrameBatch::frameGen events and stay out of everything else.
void SetPresentationEtwCompanion(DWORD processId);

// Per-frame metrics computed by PresentMon's own metrics calculator (the same
// values PresentMon's console tool writes to CSV) for the target process since
// the last call. Cleared when the target changes.
struct EtwFrameBatch {
    DWORD processId{};
    uint64_t qpcFrequency{};
    std::vector<core::FrameRecord> frames;
    std::vector<core::LatencySample> latency;   // One per displayed frame (1.19).
    std::vector<core::FrameGenEvent> frameGen;   // 2.02: what tells the game's own frames from generated ones.
    core::TraceLoss loss;         // 1.87: what Windows dropped, new since the last batch (asked once a second).
    bool reflexMarkers = false;   // 1.38: the target has sent NVIDIA Reflex markers (it has Reflex).
};
EtwFrameBatch TakePresentationFrames();

// Input latency tracking (1.19, opt-in): adds Windows' mouse and keyboard events
// (input and click to photon) to the session, and lets the PC latency reading
// through (Reflex markers themselves are always traced, 1.38). Changing it restarts a running session, so frames keep coming.
void SetPresentationEtwInputTracking(bool on);
bool PresentationEtwInputTracking();

// Process starts and stops anywhere on the system, and DLL loads inside the
// target game, since the last call. Arrive with the frame events at no extra
// cost; empty when the session isn't running (then poll instead).
struct EtwSystemEvent {
    enum class Type { ProcessStart, ProcessStop, ImageLoad } type{};
    DWORD processId{};
    std::wstring imageName;   // Exe or DLL file name, as given; empty for a stop (and possibly a DLL load).
};
std::vector<EtwSystemEvent> TakePresentationSystemEvents();

// CPU time (100 ns units) the ETW trace thread has used, all sessions so far.
uint64_t PresentationEtwCpuTime();

} // namespace spikebuster
