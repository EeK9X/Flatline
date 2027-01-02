#include "pacer_host.h"

#include "core/anticheat.h"
#include "core/limiter_store.h"
#include "core/motion.h"
#include "core/osd_share.h"

#include <tlhelp32.h>
#include <psapi.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace spikebuster::pacer {
namespace {

std::mutex g_mutex;
HostStatus g_status;
HANDLE g_mapping{};
core::PacerBlock* g_block{};
uint64_t g_generation = 0;
std::vector<DWORD> g_kept;   // Games in the background that kept their cap (Detach).
bool g_allowAntiCheat = false;
// Motion clarity settings for a game Flatline loads into as it starts (1.25):
// written as soon as the block opens, before the game sets up its graphics.
bool g_earlyMotionSet = false;
MotionRequest g_earlyMotion;
SdrHdrRequest g_sdrHdr;   // 1.43: for the attached game, written when its DLL answers.
core::DriverPacingRequest g_driverPacing = core::DriverPacingRequest::Off;   // Likewise (2.22): a Vulkan game's device is made for it.
bool g_earlyWhole = false;   // Likewise (2.26): Hide tearing, for a Vulkan game's swap chain and a DirectX 9 game's device.

void SetSdrHdrLocked(core::PacerBlock* b, DWORD processId) {
    if (!b || b->dllVersion < 14300) return;
    const bool wasOn = b->sdrHdrOn != 0;
    b->sdrHdrPeakNits = g_sdrHdr.peakNits;
    b->sdrHdrWhiteNits = g_sdrHdr.whiteNits;
    b->sdrHdrFullFrameNits = g_sdrHdr.fullFrameNits;
    b->sdrHdrSrgb = g_sdrHdr.srgb ? 1 : 0;
    if (b->dllVersion >= 15100) b->sdrHdrHighlights = g_sdrHdr.highlights;   // 1.51, was reserved.
    if (b->dllVersion >= 21600) b->testHdrDisplay = g_sdrHdr.testDisplay ? 1 : 0;
    if (b->dllVersion >= 21900) b->sdrHdrColors = g_sdrHdr.colors;
    b->sdrHdrOn = g_sdrHdr.on ? 1 : 0;
    if (g_sdrHdr.on && !wasOn) {
        // The DLL's hook thread puts SDR to HDR's hooks in when woken.
        const std::wstring name = std::wstring(core::kPacerWakePrefix) + std::to_wstring(processId);
        if (HANDLE wake = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str())) { SetEvent(wake); CloseHandle(wake); }
    }
}

std::filesystem::path ExeFolder() {
    wchar_t path[MAX_PATH * 2]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return std::filesystem::path(std::wstring(path, length)).parent_path();
}

std::filesystem::path DllPath(bool wow64) { return ExeFolder() / (wow64 ? core::kPacer32DllName : core::kPacerDllName); }

std::wstring BlockName(DWORD processId) { return std::wstring(core::kPacerBlockPrefix) + std::to_wstring(processId); }

std::wstring ErrorText(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring text = length && buffer ? std::wstring(buffer, length) : L"error " + std::to_wstring(code);
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ' || text.back() == L'.')) text.pop_back();
    return text;
}

std::wstring ProcessPath(HANDLE process) {
    wchar_t path[MAX_PATH * 2]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    return QueryFullProcessImageNameW(process, 0, path, &size) ? std::wstring(path, size) : std::wstring();
}

// File names of the DLLs loaded in the game (see ReadModulePaths).
std::vector<std::wstring> LoadedModules(DWORD processId) {
    std::vector<std::wstring> modules;
    ReadModulePaths(processId, modules);
    for (auto& path : modules) {
        const auto slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) path.erase(0, slash + 1);
    }
    return modules;
}

// Names in the game's folder and up to three folders above it (Unreal games keep
// EasyAntiCheat at the top, three levels above Binaries\Win64). Stops at a Steam
// "common" folder or a drive root, so other games' folders are never read.
std::vector<std::wstring> NearbyEntries(const std::filesystem::path& exePath) {
    std::vector<std::wstring> names;
    std::error_code ec;
    auto folder = exePath.parent_path();
    for (int level = 0; level < 4 && !folder.empty(); ++level) {
        const auto lower = core::LowerName(folder.filename().wstring());
        if (lower == L"common" || lower == L"steamapps" || folder == folder.root_path()) break;
        int count = 0;
        for (std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end && count < 400; it.increment(ec), ++count)
            names.push_back(it->path().filename().wstring());
        ec.clear();
        folder = folder.parent_path();
    }
    return names;
}

std::wstring AntiCheatIn(DWORD processId, const std::wstring& exePath) {
    return core::DetectAntiCheat(exePath, LoadedModules(processId), NearbyEntries(exePath));
}

bool OpenBlock(DWORD processId, HANDLE& mapping, core::PacerBlock*& block) {
    mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, BlockName(processId).c_str());
    if (!mapping) return false;
    // Size 0 maps the whole block, whatever size the DLL in the game made it (older DLLs make it shorter).
    block = static_cast<core::PacerBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!block || block->magic != core::kPacerMagic || block->protocol != core::kPacerProtocol) {
        if (block) UnmapViewOfFile(block);
        CloseHandle(mapping);
        mapping = nullptr;
        block = nullptr;
        return false;
    }
    return true;
}

// Base address of a 32-bit system DLL inside a 32-bit (WOW64) game.
uintptr_t Wow64ModuleBase(DWORD processId, const wchar_t* name) {
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) break;
    }
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    uintptr_t base = 0;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32FirstW(snapshot, &entry); more && !base; more = Module32NextW(snapshot, &entry)) {
        const auto address = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
        if (address < 0x100000000ull && _wcsicmp(entry.szModule, name) == 0) base = address;
    }
    CloseHandle(snapshot);
    return base;
}

// A game that is just starting: waits until Windows has loaded kernel32 into
// it (for a 32-bit game, the 32-bit one), so a remote LoadLibraryW can run.
// A few hundred milliseconds at most; false when it never happens.
bool WaitForLoader(DWORD processId, bool wow64) {
    for (int i = 0; i < 300; ++i) {
        if (wow64) { if (Wow64ModuleBase(processId, L"kernel32.dll")) return true; }
        else {
            for (const auto& name : LoadedModules(processId))
                if (_wcsicmp(name.c_str(), L"kernel32.dll") == 0) return true;
        }
        Sleep(10);
    }
    return false;
}

// Offset of an export in a 32-bit DLL from SysWOW64, read from the file mapped
// as an image (not run). 0 when missing or forwarded to another DLL.
uint32_t Wow64ExportRva(const wchar_t* dll, const char* function) {
    wchar_t folder[MAX_PATH]{};
    if (!GetSystemWow64DirectoryW(folder, MAX_PATH)) return 0;
    const auto path = std::filesystem::path(folder) / dll;
    HMODULE image = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
    if (!image) return 0;
    const auto* base = reinterpret_cast<const BYTE*>(reinterpret_cast<ULONG_PTR>(image) & ~static_cast<ULONG_PTR>(3));
    uint32_t rva = 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (dos->e_magic == IMAGE_DOS_SIGNATURE && nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (directory.VirtualAddress && directory.Size) {
            const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + directory.VirtualAddress);
            const auto* names = reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
            const auto* ordinals = reinterpret_cast<const WORD*>(base + exports->AddressOfNameOrdinals);
            const auto* functions = reinterpret_cast<const DWORD*>(base + exports->AddressOfFunctions);
            for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
                if (strcmp(reinterpret_cast<const char*>(base + names[i]), function) != 0) continue;
                const DWORD found = functions[ordinals[i]];
                const bool forwarded = found >= directory.VirtualAddress && found < directory.VirtualAddress + directory.Size;
                if (!forwarded) rva = found;
                break;
            }
        }
    }
    FreeLibrary(image);
    return rva;
}

// LoadLibraryW inside a 32-bit game: its 32-bit kernel32 (or kernelbase) base plus the export's offset.
uintptr_t Wow64LoadLibraryW(DWORD processId) {
    for (const wchar_t* dll : {L"kernel32.dll", L"kernelbase.dll"}) {
        const uintptr_t base = Wow64ModuleBase(processId, dll);
        const uint32_t rva = base ? Wow64ExportRva(dll, "LoadLibraryW") : 0;
        if (base && rva) return base + rva;
    }
    return 0;
}

// Loads the DLL with a remote LoadLibraryW, the method RTSS and Special K's
// local injection use. 64-bit kernel32 sits at the same address in every
// process; for 32-bit games the 32-bit LoadLibraryW is looked up.
bool LoadDll(DWORD processId, bool wow64, const std::filesystem::path& dll, std::wstring& error) {
    const DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE;
    HANDLE process = OpenProcess(access, FALSE, processId);
    if (!process) { error = L"Flatline couldn't open the game (" + ErrorText(GetLastError()) + L")."; return false; }
    const std::wstring path = dll.wstring();
    const SIZE_T bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    bool ok = false;
    if (!remote) {
        error = L"Flatline couldn't prepare the game (" + ErrorText(GetLastError()) + L").";
    } else if (!WriteProcessMemory(process, remote, path.c_str(), bytes, nullptr)) {
        error = L"Flatline couldn't prepare the game (" + ErrorText(GetLastError()) + L").";
    } else {
        auto loadLibrary = wow64 ? reinterpret_cast<LPTHREAD_START_ROUTINE>(Wow64LoadLibraryW(processId))
                                 : reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE thread = loadLibrary ? CreateRemoteThread(process, nullptr, 0, loadLibrary, remote, 0, nullptr) : nullptr;
        if (!loadLibrary) {
            error = L"Flatline couldn't find LoadLibraryW in the 32-bit game.";
        } else if (!thread) {
            error = L"Windows refused to start the limiter in the game (" + ErrorText(GetLastError()) + L").";
        } else {
            if (WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0) {
                DWORD code = 0;
                GetExitCodeThread(thread, &code);
                ok = code != 0;   // Low half of the module handle; 0 means LoadLibraryW failed.
                if (!ok) error = L"The game couldn't load " + dll.filename().wstring() + L".";
            } else {
                error = L"The game took too long to load the limiter.";
            }
            CloseHandle(thread);
        }
        // Leave the path in place if the thread is still running; it is a few hundred bytes.
        if (ok) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    }
    CloseHandle(process);
    return ok;
}

void SetMotionLocked(const MotionRequest& request);
void SetDriverPacingLocked();

void Finish(uint64_t generation, HostState state, std::wstring reason, std::wstring antiCheat, HANDLE mapping, core::PacerBlock* block) {
    std::lock_guard lock(g_mutex);
    if (generation != g_generation) {   // Detached meanwhile.
        if (block) { block->targetMilliFps = 0; UnmapViewOfFile(block); }
        if (mapping) CloseHandle(mapping);
        return;
    }
    g_status.state = state;
    g_status.reason = std::move(reason);
    g_status.antiCheat = std::move(antiCheat);
    g_mapping = mapping;
    g_block = block;
    if (block && g_earlyMotionSet) SetMotionLocked(g_earlyMotion);
    SetSdrHdrLocked(block, g_status.processId);
    SetDriverPacingLocked();
    g_earlyMotionSet = false;
}

void Worker(uint64_t generation, DWORD processId, bool allowAntiCheat, bool early) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) { Finish(generation, HostState::Failed, L"Flatline couldn't open the game (" + ErrorText(GetLastError()) + L").", {}, nullptr, nullptr); return; }
    const std::wstring exePath = ProcessPath(process);
    USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN, nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
    const bool wow64 = IsWow64Process2(process, &processMachine, &nativeMachine) && processMachine != IMAGE_FILE_MACHINE_UNKNOWN;
    CloseHandle(process);
    {
        std::lock_guard lock(g_mutex);
        if (generation == g_generation) g_status.wow64 = wow64;
    }

    if (early && !WaitForLoader(processId, wow64)) { Finish(generation, HostState::Failed, L"The game didn't finish starting.", {}, nullptr, nullptr); return; }
    const std::wstring antiCheat = AntiCheatIn(processId, exePath);
    if (!antiCheat.empty() && !allowAntiCheat) {
        Finish(generation, HostState::Blocked, L"This game uses " + antiCheat + L", so Flatline's limiter stays out of it.", antiCheat, nullptr, nullptr);
        return;
    }

    HANDLE mapping{};
    core::PacerBlock* block{};
    if (!OpenBlock(processId, mapping, block)) {   // Not loaded yet (an earlier Flatline run may have loaded it).
        const auto dll = DllPath(wow64);
        std::error_code ec;
        if (!std::filesystem::exists(dll, ec)) { Finish(generation, HostState::Failed, dll.filename().wstring() + L" is missing. Keep it next to Flatline.exe.", {}, nullptr, nullptr); return; }
        HANDLE hdr = nullptr, nvidia = nullptr, tear = nullptr;
        {
            std::lock_guard lock(g_mutex);
            const auto ask = [&](const wchar_t* prefix) { return CreateEventW(nullptr, TRUE, FALSE, (std::wstring(prefix) + std::to_wstring(processId)).c_str()); };
            if (generation == g_generation && g_sdrHdr.on && g_sdrHdr.holdGame) hdr = ask(core::kPacerHdrPrefix);
            if (generation == g_generation && g_driverPacing == core::DriverPacingRequest::On) nvidia = ask(core::kPacerNvidiaPrefix);
            if (generation == g_generation && g_earlyWhole) tear = ask(core::kPacerTearPrefix);
        }
        std::wstring error;
        const bool loaded = LoadDll(processId, wow64, dll, error);
        if (hdr) CloseHandle(hdr);
        if (nvidia) CloseHandle(nvidia);
        if (tear) CloseHandle(tear);
        if (!loaded) { Finish(generation, HostState::Failed, error, {}, nullptr, nullptr); return; }
        for (int i = 0; i < 40 && !OpenBlock(processId, mapping, block); ++i) Sleep(50);
        if (!block) { Finish(generation, HostState::Failed, L"The limiter loaded but didn't answer.", {}, nullptr, nullptr); return; }
    }
    Finish(generation, HostState::Running, {}, antiCheat, mapping, block);
}

// 1.85: the overlay's pixels for motion clarity's picture (core/osd_share.h).
struct OsdShare {
    DWORD processId = 0;
    HANDLE mapping{};
    void* view{};
    uint32_t first = 0;          // The first picture written to this section: older answers are from before.
    ULONGLONG retryAt = 0;
} g_osdShare;

void CloseOsdShareLocked() {
    if (g_osdShare.view) {
        core::OsdShareWrite(g_osdShare.view, core::OsdPicture{}, nullptr);   // Nothing left over in the game's picture.
        UnmapViewOfFile(g_osdShare.view);
    }
    if (g_osdShare.mapping) CloseHandle(g_osdShare.mapping);
    g_osdShare = OsdShare{};
}

void Uncap(core::PacerBlock* b) {
    b->targetMilliFps = 0;
    if (b->dllVersion >= core::kLoadCapDll) b->loadCapLowMilliFps = 0;
    if (b->dllVersion >= core::kTearHideDll) b->tearHide = 0;
}

// The game's own frames and picture; the DLL stays until the game closes.
void PassThrough(core::PacerBlock* b) {
    Uncap(b);
    if (b->dllVersion >= 12400 && b->motionMode) { b->motionMode = 0; b->motionPicks = b->motionPicks + 1; b->motionSequence = b->motionSequence + 1; }
    if (b->dllVersion >= 14200) { b->hdrFixOn = 0; b->hdrFixCompare = 0; }   // 1.42: the game's picture as it is.
    if (b->dllVersion >= 14300) b->sdrHdrOn = 0;   // 1.43: a converted game shows plain SDR again.
}

void CloseLocked(bool keepCap = false) {
    CloseOsdShareLocked();
    if (g_block) {
        std::erase(g_kept, g_status.processId);
        if (keepCap) g_kept.push_back(g_status.processId);
        else PassThrough(g_block);
        g_block->appSequence = g_block->appSequence + 1;
        UnmapViewOfFile(g_block);
        g_block = nullptr;
    }
    if (g_mapping) { CloseHandle(g_mapping); g_mapping = nullptr; }
}

} // namespace

std::wstring FindAntiCheat(DWORD processId, bool& checked) {
    checked = false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};
    const std::wstring exePath = ProcessPath(process);
    CloseHandle(process);
    const auto modules = LoadedModules(processId);
    checked = !exePath.empty() && !modules.empty();
    return core::DetectAntiCheat(exePath, modules, NearbyEntries(exePath));
}

bool DllAvailable() {
    std::error_code ec;
    return std::filesystem::exists(DllPath(false), ec);
}

void Attach(DWORD processId, bool allowAntiCheat, const StartRequest* starting) {
    std::lock_guard lock(g_mutex);
    if (processId == 0) return;
    if (g_status.processId == processId && g_status.state != HostState::Idle && g_allowAntiCheat == allowAntiCheat) return;
    g_allowAntiCheat = allowAntiCheat;
    CloseLocked();
    g_status = HostStatus{};
    g_status.state = HostState::Checking;
    g_status.processId = processId;
    g_earlyMotionSet = starting != nullptr;
    const StartRequest request = starting ? *starting : StartRequest{};
    g_earlyMotion = request.motion;
    g_sdrHdr = request.sdrHdr;
    g_driverPacing = request.driverPacing;
    g_earlyWhole = request.wholeFrames;
    const uint64_t generation = ++g_generation;
    std::thread(Worker, generation, processId, allowAntiCheat, starting != nullptr).detach();
}

void Detach(bool keepCap) {
    std::lock_guard lock(g_mutex);
    CloseLocked(keepCap);
    ++g_generation;
    g_status = HostStatus{};
}

namespace {
// Call with g_mutex held.
void ChangeKeptLocked(void (*change)(core::PacerBlock*)) {
    for (const DWORD processId : g_kept) {
        HANDLE mapping{};
        core::PacerBlock* block{};
        if (!OpenBlock(processId, mapping, block)) continue;   // That game has closed.
        change(block);
        block->appSequence = block->appSequence + 1;
        UnmapViewOfFile(block);
        CloseHandle(mapping);
    }
}
} // namespace

void UncapKept() {
    std::lock_guard lock(g_mutex);
    ChangeKeptLocked(Uncap);
}

void ReleaseAll() {
    Detach();
    std::lock_guard lock(g_mutex);
    ChangeKeptLocked(PassThrough);
    g_kept.clear();
}

DWORD AttachedProcess() {
    std::lock_guard lock(g_mutex);
    return g_status.state == HostState::Idle ? 0 : g_status.processId;
}

void SetCap(double fps, core::PacingPoint point, bool ramp) {
    std::lock_guard lock(g_mutex);
    if (!g_block) return;
    const int32_t milliFps = fps > 0 ? static_cast<int32_t>(fps * 1000.0 + 0.5) : 0;
    const int32_t pointValue = static_cast<int32_t>(point);
    const int32_t rampValue = ramp ? 1 : 0;
    if (g_block->targetMilliFps == milliFps && g_block->pacingPoint == pointValue && g_block->ramp == rampValue) return;
    g_block->pacingPoint = pointValue;
    g_block->ramp = rampValue;
    g_block->targetMilliFps = milliFps;
    g_block->appSequence = g_block->appSequence + 1;
}

void SetLoadCap(int lowFps) {
    std::lock_guard lock(g_mutex);
    if (!g_block || g_block->dllVersion < core::kLoadCapDll) return;
    const int32_t value = lowFps > 0 ? lowFps * 1000 : 0;
    if (g_block->loadCapLowMilliFps != value) g_block->loadCapLowMilliFps = value;
}

void SetTearHide(core::TearHideWay way, double capFps, int moveMilli) {
    std::lock_guard lock(g_mutex);
    if (!g_block || g_block->dllVersion < core::kTearHideDll) return;
    g_block->tearCapMilliFps = capFps > 0 ? static_cast<int32_t>(capFps * 1000.0 + 0.5) : 0;
    g_block->tearMoveMilli = moveMilli;
    g_block->tearHide = static_cast<int32_t>(way);
}

void SetGpuCut(bool on) {
    std::lock_guard lock(g_mutex);
    if (!g_block || g_block->dllVersion < 13900) return;
    const int32_t value = on ? 1 : 0;
    if (g_block->gpuCut != value) g_block->gpuCut = value;
}

void SetDriverPacing(core::DriverPacingRequest request) {
    std::lock_guard lock(g_mutex);
    g_driverPacing = request;
    SetDriverPacingLocked();
}

namespace {
void SetDriverPacingLocked() {
    if (!g_block || g_block->dllVersion < 15700) return;
    const auto value = static_cast<int32_t>(g_driverPacing);
    if (g_block->driverPacing != value) g_block->driverPacing = value;
}
} // namespace

void SetMotion(const MotionRequest& request) {
    std::lock_guard lock(g_mutex);
    SetMotionLocked(request);
}

namespace {
void SetMotionLocked(const MotionRequest& request) {
    if (!g_block || g_block->dllVersion < 12400) return;
    auto* b = g_block;
    // 1.60: a game still running an older FlatlinePacer.dll would show the added
    // refreshes from its own thread (the fault 1.56 turned off): only off goes to it.
    // 1.97: nor steady motion to one that doesn't have it.
    const int32_t mode = b->dllVersion >= (request.mode == core::MotionMode::Steady ? core::kMotionSteadyDll : core::kMotionPresenterDll) ? static_cast<int32_t>(request.mode) : 0;
    if (b->motionMode == mode && b->motionContentMilliHz == request.contentMilliHz && b->motionGainMilli == request.gainMilli &&
        b->motionGammaMilli == request.gammaMilli && b->motionCompare == (request.compare ? 1 : 0) &&
        (b->dllVersion < 13400 || b->motionLcd == (request.lcd ? 1 : 0)) &&
        (b->dllVersion < 14900 || b->motionCrtScan == request.crtScan) &&
        (b->dllVersion < core::kMotionSteadyDll || b->motionAnyRate == (request.anyRate ? 1 : 0)) &&
        (b->dllVersion < core::kMotionStrobeDll || b->motionMayStrobe == (request.mayStrobe ? 1 : 0))) return;
    if (b->dllVersion >= 13400) b->motionLcd = request.lcd ? 1 : 0;
    if (b->dllVersion >= 14900) b->motionCrtScan = request.crtScan;
    if (b->dllVersion >= core::kMotionSteadyDll) b->motionAnyRate = request.anyRate ? 1 : 0;
    if (b->dllVersion >= core::kMotionStrobeDll) b->motionMayStrobe = request.mayStrobe ? 1 : 0;
    b->motionContentMilliHz = request.contentMilliHz;
    b->motionGainMilli = request.gainMilli;
    b->motionGammaMilli = request.gammaMilli;
    b->motionCompare = request.compare ? 1 : 0;
    if (b->motionMode != mode) b->motionPicks = b->motionPicks + 1;   // Older DLLs ignore it (it was reserved).
    b->motionSequence = b->motionSequence + 1;
    b->motionMode = mode;
}
} // namespace

void SetHdrFix(const HdrFixRequest& request) {
    std::lock_guard lock(g_mutex);
    if (!g_block || g_block->dllVersion < 14200) return;
    auto* b = g_block;
    b->hdrFixBlack = request.blackFloor ? 1 : 0;
    b->hdrFixTargetNits = request.targetNits;
    b->hdrFixBrightnessPct = request.brightnessPct;
    b->hdrFixWhiteNits = request.whiteNits;
    b->hdrFixGamePeakNits = request.gamePeakNits;   // Older DLLs ignore it (it was reserved).
    b->hdrFixCompare = request.compare ? 1 : 0;
    b->hdrFixOn = request.on ? 1 : 0;
}

void SetSdrHdr(const SdrHdrRequest& request) {
    std::lock_guard lock(g_mutex);
    g_sdrHdr = request;
    SetSdrHdrLocked(g_block, g_status.processId);
}

#if FLATLINE_SCREENSHOTS
void SetSampleStatus(const HostStatus& status) {
    std::lock_guard lock(g_mutex);
    g_status = status;
}
#endif

bool ShareOverlay(const core::OsdPicture& picture, const uint32_t* pixels) {
    std::lock_guard lock(g_mutex);
    const auto* b = g_block;
    // Only a 1.85 DLL with motion clarity on for this game draws it.
    if (!b || b->dllVersion < core::kMotionOsdDll || !b->motionMode) { CloseOsdShareLocked(); return false; }
    if (g_osdShare.processId != g_status.processId) CloseOsdShareLocked();
    if (!g_osdShare.view) {
        // The DLL makes the section when motion clarity first shows; until then, a look a second.
        const ULONGLONG now = GetTickCount64();
        if (now < g_osdShare.retryAt) return false;
        g_osdShare.retryAt = now + 1000;
        const std::wstring name = std::wstring(core::kOsdSharePrefix) + std::to_wstring(g_status.processId);
        g_osdShare.mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name.c_str());
        if (g_osdShare.mapping) g_osdShare.view = MapViewOfFile(g_osdShare.mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, core::kOsdShareBytes);
        if (!g_osdShare.view) { CloseOsdShareLocked(); g_osdShare.retryAt = now + 1000; return false; }
        g_osdShare.processId = g_status.processId;
    }
    const uint32_t seq = core::OsdShareWrite(g_osdShare.view, picture, pixels);
    if (!g_osdShare.first) g_osdShare.first = seq;
    const uint32_t shown = b->motionOsdShown;
    return core::OsdSharedPictureShown(shown, g_osdShare.first, seq);
}

HostStatus Status() {
    std::lock_guard lock(g_mutex);
    HostStatus copy = g_status;
    if (g_block) {
        if (g_block->dllVersion >= core::kMotionStrobeDll) g_block->motionAppBeat = g_block->motionAppBeat + 1;   // Asked for at least once a second.
        const auto* b = g_block;
        copy.pacerState = static_cast<core::PacerState>(b->state);
        copy.apis = b->apis;
        copy.presents = b->presents;
        copy.pacedFrames = b->pacedFrames;
        copy.lateFrames = b->lateFrames;
        copy.appliedIntervalUs = b->appliedIntervalUs;
        copy.avgWaitUs = b->avgWaitUs;
        copy.heartbeatMs = b->heartbeatMs;
        wchar_t hook[32]{};
        for (size_t i = 0; i + 1 < std::size(hook) && b->lastHook[i]; ++i) hook[i] = b->lastHook[i];
        copy.lastHook = hook;
        copy.dllVersion = b->dllVersion;
        if (b->dllVersion >= 11200) {   // Older DLLs have a shorter block.
            copy.upscaler = b->upscaler;
            copy.upscalerQuality = b->upscalerQuality;
            copy.upscalerPreset = b->upscalerPreset;
            copy.renderWidth = b->renderWidth;
            copy.renderHeight = b->renderHeight;
            copy.outputWidth = b->outputWidth;
            copy.outputHeight = b->outputHeight;
            copy.upscalerHooks = b->upscalerHooks;
            copy.upscaleTickMs = b->upscaleTickMs;
        }
        if (b->dllVersion >= 21200) {
            copy.upscalerGivenQuality = b->upscalerGivenQuality;
            copy.upscalerTranslated = b->upscalerTranslated != 0;
        }
        if (b->dllVersion >= 12400) {
            copy.motionCapable = b->dllVersion >= core::kMotionPresenterDll;
            copy.motionState = static_cast<core::MotionState>(b->motionState);
            copy.motionError = b->motionError;
            copy.motionApi = b->motionApi;
            copy.motionFormat = b->motionFormat;
            copy.motionRatio = b->motionRatioMilli / 1000.0;
            copy.motionRefreshHz = b->motionRefreshMilliHz / 1000.0;
            copy.motionFrames = b->motionFrames;
            copy.motionSubframes = b->motionSubframes;
            copy.motionLate = b->motionLate;
            copy.motionPauses = b->motionPauses;
            copy.motionHdr = b->motionHdr != 0;
            copy.motionPeakNits = b->motionPeakNits;
        }
        if (b->dllVersion >= 12900) copy.presentApi = b->presentApi;
        if (b->dllVersion >= 18100) {   // 1.81: how the DLL found the game's DXGI Present.
            copy.dxgiJoin = b->dxgiJoin;
            wchar_t wrapper[std::size(b->dxgiWrapper)]{};
            std::copy(std::begin(b->dxgiWrapper), std::end(b->dxgiWrapper) - 1, wrapper);
            copy.dxgiWrapper = wrapper;
        }
        if (b->dllVersion >= 13300) {
            copy.motionAblBudgetNits = b->motionAblBudgetNits;
            copy.motionAblLimitNits = b->motionAblLimitNits;
            copy.motionQueueKeep = b->motionQueueKeep;
        }
        if (b->dllVersion >= core::kMotionPresenterDll) {
            copy.motionMissed = b->motionMissed;
            copy.motionDropped = b->motionDropped;
            copy.motionOverlayChain = b->motionOverlayChain;
            copy.motionHold = b->motionHold != 0;
            copy.motionSelfPaced = b->motionSelfPaced != 0;
            copy.motionTimed = b->motionTimed != 0;
            copy.motionGateMicros = b->motionGateMicros;
        }
        if (b->dllVersion >= core::kMotionReasonsDll) {
            copy.motionReasons = true;
            copy.motionWait = b->motionWait;
            copy.motionWaitSeen = b->motionWaitSeen;
            copy.motionShows = b->motionShows;
            copy.motionStep = b->motionStep;
            copy.motionStepError = b->motionStepError;
            copy.motionHave = b->motionHave;
            copy.motionSetup = b->motionSetup;
            copy.motionSubmits = b->motionSubmits;
        }
        if (b->dllVersion >= core::kMotionLockDll) {
            copy.motionCheckOnly = b->motionCheckOnly != 0;
            copy.motionLocked = b->motionLocked != 0;
            copy.motionOwnPace = b->motionOwnPace != 0;
            copy.motionFast = b->motionFast;
            copy.motionStatPresents = b->motionStatPresents;
            copy.motionStatRefreshes = b->motionStatRefreshes;
            copy.motionOwnWaits = b->motionOwnWaits;
            copy.motionVblankWaits = b->motionVblankWaits;
            copy.motionPresentStatusCount = b->motionPresentStatusCount;
            copy.motionLockLosses = b->motionLockLosses;
            copy.motionTurnMicros = b->motionTurnMicros;
            copy.motionPresentStatus = b->motionPresentStatus;
        }
        if (b->dllVersion >= core::kMotionLandingDll) {
            copy.motionLanding = true;
            copy.motionLandPictures = b->motionLandPictures;
            copy.motionLandOnTime = b->motionLandOnTime;
            copy.motionLandShared = b->motionLandShared;
            copy.motionLandRepeats = b->motionLandRepeats;
            copy.motionLandSlips = b->motionLandSlips;
            copy.motionLandLongest = b->motionLandLongest;
            copy.motionPeriodSamples = b->motionPeriodSamples;
            copy.motionPeriodOff = b->motionPeriodOff;
            copy.motionPeriodMinNanos = b->motionPeriodMinNanos;
            copy.motionPeriodMaxNanos = b->motionPeriodMaxNanos;
            copy.motionScreenSamples = b->motionScreenSamples;
            copy.motionScreenMinMicros = b->motionScreenMinMicros;
            copy.motionScreenMaxMicros = b->motionScreenMaxMicros;
            copy.motionScreenAvgMicros = b->motionScreenAvgMicros;
        }
        if (b->dllVersion >= core::kMotionPeriodDll) {
            copy.motionPeriodJudged = true;
            copy.motionPeriodNoise = b->motionPeriodNoise;
            copy.motionPeriodLong = b->motionPeriodLong;
            copy.motionPeriodShort = b->motionPeriodShort;
        }
        if (b->dllVersion >= core::kMotionWholeDll) copy.motionPeriodWhole = b->motionPeriodWhole;
        if (b->dllVersion >= core::kMotionLatchDll) {
            copy.motionAgeSamples = b->motionAgeSamples;
            copy.motionAgeMinMicros = b->motionAgeMinMicros;
            copy.motionAgeMaxMicros = b->motionAgeMaxMicros;
            copy.motionAgeAvgMicros = b->motionAgeAvgMicros;
            copy.motionLeadMicros = b->motionLeadMicros;
            copy.motionLeadLates = b->motionLeadLates;
        }
        if (b->dllVersion >= core::kMotionProofDll) {
            copy.motionProofState = b->motionProofState;
            copy.motionProofLast = b->motionProofLast;
            copy.motionProofFailures = b->motionProofFailures;
            copy.motionProofs = b->motionProofs;
            copy.motionProofClean = b->motionProofClean;
            copy.motionProofNeeded = b->motionProofNeeded;
            copy.motionStandby = b->motionStandby != 0;
            copy.motionStrobing = b->dllVersion >= core::kMotionStrobeDll && b->motionStrobing != 0;
        }
        if (b->dllVersion >= core::kMotionSteadyDll) {
            copy.steadyAdvanced = b->steadyAdvanced;
            copy.steadyRepeats = b->steadyRepeats;
            copy.steadyCuts = b->steadyCuts;
            copy.steadyCompareMicros = b->steadyCompareMicros;
            copy.steadyShowMicros = b->steadyShowMicros;
        }
        if (b->dllVersion >= core::kMotionPaceDll) {
            copy.steadyTorn = b->steadyTorn;
            copy.steadyLate = b->steadyLate;
            copy.motionLandMillis = b->motionLandMillis;
        }
        if (b->dllVersion >= 13900) {
            copy.gpuCutState = static_cast<core::GpuCutState>(b->gpuCutState);
            copy.leadUs = b->leadUs;
            copy.gpuFrameUs = b->gpuFrameUs;
            copy.gpuQueuedMilli = b->gpuQueuedMilli;
            copy.gpuCutWaitUs = b->gpuCutWaitUs;
            copy.gpuCutFrames = b->gpuCutFrames;
        }
        if (b->dllVersion >= 15700) {
            copy.driverPacingState = static_cast<core::DriverPacingState>(b->driverPacingState);
            copy.driverIntervalUs = b->driverIntervalUs;
        }
        if (b->dllVersion >= core::kLoadCapDll) {
            copy.loadCapState = static_cast<core::LoadCapState>(b->loadCapState);
            copy.loadCapFps = b->loadCapNowMilliFps / 1000.0;
            copy.loadCapWorkUs = b->loadCapWorkUs;
            copy.loadCapDrops = b->loadCapDrops;
            copy.loadCapRaises = b->loadCapRaises;
            copy.loadCapFrames = b->loadCapFrames;
            copy.loadCapMissed = b->loadCapMissed;
        }
        if (b->dllVersion >= core::kTearHideDll) {
            copy.tearState = static_cast<core::TearHideState>(b->tearState);
            copy.tearFps = b->tearRateMilliFps / 1000.0;
            copy.tearScreenHz = b->tearScreenMilliHz / 1000.0;
            copy.tearBeforeUs = b->tearBeforeUs;
            copy.tearFrames = b->tearFrames;
            copy.tearRepeats = b->tearRepeats;
            copy.tearDrains = b->tearDrains;
            copy.tearWaiting = b->tearWaiting;
        }
        if (b->dllVersion >= 14100) {
            copy.hdrSignal = static_cast<core::HdrSignal>(b->hdrSignal);
            copy.hdrColorSpace = b->hdrColorSpace;
            copy.hdrFormat = b->hdrFormat;
            copy.hdrGuessed = b->hdrGuessed != 0;
            copy.hdrDisplayOn = b->hdrDisplayOn == 1;
            if (b->dllVersion >= 14200) copy.hdrFixState = b->hdrFixState;
            if (b->dllVersion >= 14300) { copy.sdrHdrState = b->sdrHdrState; copy.sdrHdrReason = b->sdrHdrReason; }
            if (b->dllVersion >= 21900) copy.sdrHdrSeen = b->sdrHdrSeen;
            if (b->dllVersion >= 15800 && b->hdrMadeBy >= 0 && b->hdrMadeBy <= 2) copy.hdrMadeBy = static_cast<core::HdrMadeBy>(b->hdrMadeBy);
        }
        if (copy.pacerState == core::PacerState::Failed && copy.state == HostState::Running) {
            copy.state = HostState::Failed;
            copy.reason = L"The limiter couldn't hook the game's graphics (code " + std::to_wstring(b->error) + L").";
        }
    }
    return copy;
}

// Reads the game's loader list from outside with memory reads
// (EnumProcessModulesEx): no thread is started in the game and no lock taken
// there. False when the game can't be opened for reading (anti-cheat).
bool ReadModulePaths(DWORD processId, std::vector<std::wstring>& paths) {
    paths.clear();
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, processId);
    if (!process) return false;
    std::vector<HMODULE> handles(512);
    bool ok = false;
    // The list can change while a DLL loads: grow and retry a couple of times.
    for (int attempt = 0; attempt < 3 && !ok; ++attempt) {
        DWORD needed = 0;
        if (!K32EnumProcessModulesEx(process, handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed, LIST_MODULES_ALL)) continue;
        const size_t count = needed / sizeof(HMODULE);
        if (count > handles.size()) { handles.resize(count + 64); continue; }
        handles.resize(count);
        ok = true;
    }
    if (ok) {
        wchar_t path[MAX_PATH * 2];
        for (HMODULE module : handles) {
            const DWORD length = K32GetModuleFileNameExW(process, module, path, static_cast<DWORD>(std::size(path)));
            if (length) paths.emplace_back(path, length);
        }
    }
    CloseHandle(process);
    return ok;
}

std::vector<std::wstring> ModulePaths(DWORD processId) {
    std::vector<std::wstring> modules;
    ReadModulePaths(processId, modules);
    return modules;
}

} // namespace spikebuster::pacer
