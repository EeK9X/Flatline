// 2.05: games in the background keep their cap while Flatline runs, and lose it when Flatline closes. Two copies of this program
// stand in for the games; each has the block FlatlinePacer.dll would make, so nothing is loaded into them.
#include "app/pacer_host.h"
#include "core/pacer_protocol.h"

#include <cstdio>
#include <iterator>
#include <string>

namespace core = spikebuster::core;
namespace pc = spikebuster::pacer;

namespace {

int g_failed = 0;
void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

struct Game {
    PROCESS_INFORMATION process{};
    HANDLE mapping{};
    core::PacerBlock* block{};
    Game() {
        wchar_t self[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
        std::wstring line = L"\"" + std::wstring(self) + L"\" --game";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return;
        const std::wstring name = std::wstring(core::kPacerBlockPrefix) + std::to_wstring(process.dwProcessId);
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(core::PacerBlock), name.c_str());
        block = mapping ? static_cast<core::PacerBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
        if (!block) return;
        block->magic = core::kPacerMagic;
        block->protocol = core::kPacerProtocol;
        block->state = static_cast<int32_t>(core::PacerState::Ready);
        block->dllVersion = 20500;
    }
    ~Game() {
        if (block) UnmapViewOfFile(block);
        if (mapping) CloseHandle(mapping);
        if (!process.hProcess) return;
        TerminateProcess(process.hProcess, 0);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    // As when the game comes to the front.
    bool Play(double fps) {
        pc::Attach(process.dwProcessId);
        for (int i = 0; i < 200 && pc::Status().state != pc::HostState::Running; ++i) Sleep(50);
        pc::SetCap(fps, core::PacingPoint::Smooth, false);
        return pc::Status().state == pc::HostState::Running;
    }
};

} // namespace

int main(int argc, char**) {
    if (argc > 1) { Sleep(60000); return 0; }
    Game first, second, third;
    if (!first.block || !second.block || !third.block) { Check(false, "the stand-in games start"); return 1; }
    Check(first.Play(60) && first.block->targetMilliFps == 60000, "the game in front is capped");
    pc::Detach(true);
    Check(second.Play(90) && second.block->targetMilliFps == 90000, "so is the next one");
    Check(first.block->targetMilliFps == 60000, "and the first keeps its cap in the background");
    pc::Detach(true);
    first.block->loadCapLowMilliFps = 40000;
    first.block->hdrFixOn = 1;
    Check(third.Play(30) && second.block->targetMilliFps == 90000, "two games in the background keep theirs");
    pc::UncapKept();
    Check(first.block->targetMilliFps == 0 && second.block->targetMilliFps == 0 && first.block->loadCapLowMilliFps == 0, "Remove all caps: the games in the background run free");
    Check(first.block->hdrFixOn == 1 && third.block->targetMilliFps == 30000, "and nothing else changes");
    first.block->targetMilliFps = 60000;
    second.block->targetMilliFps = 90000;
    first.block->loadCapLowMilliFps = 40000;
    pc::ReleaseAll();
    Check(third.block->targetMilliFps == 0, "Flatline closes: the game in front runs free");
    Check(first.block->targetMilliFps == 0 && second.block->targetMilliFps == 0, "and so do the games in the background");
    Check(first.block->loadCapLowMilliFps == 0 && first.block->hdrFixOn == 0, "with nothing else of Flatline's left on");
    return g_failed;
}
