// The app holds a lock for as long as it wants anything from this game. Windows frees the lock when the app ends, a
// crash included, and the thread below wakes up and turns everything off. It sleeps until then.
#include "guard.h"

#include <windows.h>
#include <string>

namespace {

struct Guard {
    spikebuster::core::PacerBlock* block;
    HANDLE lock;   // Local\FlatlineRustPacerLock.<game>: held by the app.
    HANDLE held;   // Local\FlatlineRustPacerHeld.<game>: set by the app once it holds the lock.
};

DWORD WINAPI Watch(void* data) {
    const auto guard = *static_cast<Guard*>(data);
    while (WaitForSingleObject(guard.held, INFINITE) == WAIT_OBJECT_0) {
        const DWORD freed = WaitForSingleObject(guard.lock, INFINITE);
        if (freed != WAIT_OBJECT_0 && freed != WAIT_ABANDONED) break;
        auto* b = guard.block;
        b->targetMilliFps = 0;
        b->gpuCut = 0;
        b->driverPacing = 0;
        b->loadCapLowMilliFps = 0;
        b->motionMode = 0;
        b->motionSequence = b->motionSequence + 1;
        b->hdrFixOn = 0;
        b->hdrFixCompare = 0;
        b->sdrHdrOn = 0;
        b->appSequence = b->appSequence + 1;
        ReleaseMutex(guard.lock);
    }
    return 0;
}

} // namespace

void StartGuard(spikebuster::core::PacerBlock* block) {
    static Guard guard;   // Lives as long as the game: this DLL is never unloaded.
    if (!block) return;
    const std::wstring game = std::to_wstring(GetCurrentProcessId());
    guard = {block, CreateMutexW(nullptr, FALSE, (L"Local\\FlatlineRustPacerLock." + game).c_str()),
             CreateEventW(nullptr, FALSE, FALSE, (L"Local\\FlatlineRustPacerHeld." + game).c_str())};
    if (!guard.lock || !guard.held) return;
    if (HANDLE thread = CreateThread(nullptr, 64 * 1024, Watch, &guard, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) CloseHandle(thread);
}
