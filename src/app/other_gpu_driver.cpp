#include "other_gpu_driver.h"

#include <windows.h>

#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <iterator>

#include "core/gpu_apis.h"

namespace flatline::othergpu {
namespace {

namespace core = spikebuster::core;

std::filesystem::path g_backupFile;

HMODULE Load(const wchar_t* dll) { return LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); }

template <class F> bool Find(HMODULE dll, const char* name, F& function) {
    function = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
    return function != nullptr;
}

// A connection to AMD's driver for one job. The DLL stays loaded: it starts threads of its own.
class Adl {
public:
    Adl() {
        static const HMODULE dll = Load(L"atiadlxx.dll");
        if (!dll) return;
        installed = true;
        int (*create)(void* (*)(int), int, void**) = nullptr;
        if (!Find(dll, "ADL2_Main_Control_Create", create) || !Find(dll, "ADL2_Main_Control_Destroy", destroy_)) return;
        Find(dll, "ADL2_Adapter_NumberOfAdapters_Get", api.adapterCount);
        Find(dll, "ADL2_Adapter_AdapterInfo_Get", api.adapterInfo);
        Find(dll, "ADL2_Display_DisplayInfo_Get", api.displayInfo);
        Find(dll, "ADL2_Display_FreeSyncState_Get", api.freeSyncGet);
        Find(dll, "ADL2_Display_FreeSyncState_Set", api.freeSyncSet);
        Find(dll, "ADL2_Chill_Caps_Get", api.chillCaps);
        Find(dll, "ADL2_CHILL_SettingsX2_Get", api.chillGet);
        Find(dll, "ADL2_CHILL_SettingsX2_Set", api.chillSet);
        Find(dll, "ADL2_User_Settings_Notify", api.settingsNotify);
        api.release = [](void* p) { std::free(p); };
        ready = create([](int size) -> void* { return std::malloc(static_cast<size_t>(size)); }, 1, &api.context) >= 0 && api.context;
    }
    ~Adl() { if (ready) destroy_(api.context); }
    Adl(const Adl&) = delete;
    Adl& operator=(const Adl&) = delete;

    bool installed = false, ready = false;
    core::AdlApi api;

private:
    int (*destroy_)(void*) = nullptr;
};

std::string ReadNotes() {
    std::ifstream file(g_backupFile, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
}

bool SaveNotes(const std::string& text) {
    if (g_backupFile.empty()) return false;
    std::error_code ec;
    if (text.empty()) { std::filesystem::remove(g_backupFile, ec); return !ec; }
    std::filesystem::create_directories(g_backupFile.parent_path(), ec);   // Data is made with its first file.
    const auto temp = g_backupFile.wstring() + L".tmp";
    {
        std::ofstream file(std::filesystem::path(temp), std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file.flush()) return false;
    }
    return MoveFileExW(temp.c_str(), g_backupFile.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

template <class Job> bool WithSwitches(std::wstring& error, Job job) {
    Adl adl;
    if (!adl.ready) { error = L"The AMD driver didn't answer."; return false; }
    core::AmdSwitches switches(adl.api, core::ParseAmdNotes(ReadNotes()), SaveNotes);
    return job(switches);
}

std::wstring DisplayCardName(const wchar_t* vendor) {
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    std::wstring name;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i)
        if (wcsstr(device.DeviceID, vendor) && (name.empty() || (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE))) name = device.DeviceString;
    return name;
}

core::OtherGpu ReadIntelCard() {
    static const HMODULE dll = Load(L"ControlLib.dll");
    core::OtherGpu none;
    uint32_t (*init)(core::CtlInit*, void**) = nullptr;
    uint32_t (*close)(void*) = nullptr;
    core::CtlApi api;
    if (!dll || !Find(dll, "ctlInit", init) || !Find(dll, "ctlClose", close) || !Find(dll, "ctlEnumerateDevices", api.devices) ||
        !Find(dll, "ctlEnumerateDisplayOutputs", api.outputs) || !Find(dll, "ctlGetIntelArcSyncInfoForMonitor", api.arcMonitor) ||
        !Find(dll, "ctlGetIntelArcSyncProfile", api.arcProfile)) return none;
    core::CtlInit args{};
    args.size = sizeof(args);
    args.appVersion = (1u << 16) | 1u;   // Interface 1.1.
    if (init(&args, &api.handle) != 0 || !api.handle) return none;
    auto name = DisplayCardName(L"VEN_8086");
    if (name.empty()) name = L"Intel graphics";
    const auto gpu = core::ReadIntel(api, name);
    close(api.handle);
    return gpu;
}

}  // namespace

void SetBackupFile(std::filesystem::path file) { g_backupFile = std::move(file); }

bool HasBackup() { return !g_backupFile.empty() && !core::ParseAmdNotes(ReadNotes()).empty(); }

core::OtherGpu Read() {
    {
        Adl adl;
        if (adl.ready)
            if (auto gpu = core::ReadAmd(adl.api); gpu.vendor != core::OtherVendor::None) return gpu;
    }
    return ReadIntelCard();
}

bool SetCap(int fps, std::wstring& error) {
    return WithSwitches(error, [&](core::AmdSwitches& s) { return s.SetCap(fps, error); });
}
bool FreeSyncOff(const std::wstring& device, bool& changed, std::wstring& error) {
    return WithSwitches(error, [&](core::AmdSwitches& s) { return s.FreeSyncOff(device, changed, error); });
}
bool RestoreCap(std::wstring& error) {
    return !HasBackup() || WithSwitches(error, [&](core::AmdSwitches& s) { return s.RestoreCap(error); });
}
bool RestoreFreeSync(std::wstring& error) {
    return !HasBackup() || WithSwitches(error, [&](core::AmdSwitches& s) { return s.RestoreFreeSync(error); });
}

bool RestoreAll(std::wstring& error) {
    if (!HasBackup()) return true;
    if (!Adl().installed) { SaveNotes({}); return true; }   // The AMD driver is gone, and its settings with it.
    return WithSwitches(error, [&](core::AmdSwitches& s) {
        const bool cap = s.RestoreCap(error);
        return s.RestoreFreeSync(error) && cap;
    });
}

}  // namespace flatline::othergpu
