// Stand-in for AMD's atiadlxx.dll and Intel's ControlLib.dll (tests only, never shipped). The UI test puts it
// in System32 under both names, on a machine that has neither. What the driver "holds" is in the INI file named
// by FLATLINE_FAKE_GPU, so the test can set it and see what Flatline wrote:
//   [gpu] vendor=amd|intel  device=\\.\DISPLAY1  freesync=4  chill=0  chillMin=60  chillMax=120  profile=4
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "core/gpu_apis.h"

using namespace spikebuster::core;

namespace {

std::wstring File() {
    wchar_t path[MAX_PATH]{};
    GetEnvironmentVariableW(L"FLATLINE_FAKE_GPU", path, MAX_PATH);
    return path;
}
int Get(const wchar_t* key, int fallback = 0) { return static_cast<int>(GetPrivateProfileIntW(L"gpu", key, static_cast<INT>(fallback), File().c_str())); }
void Set(const wchar_t* key, int value) { WritePrivateProfileStringW(L"gpu", key, std::to_wstring(value).c_str(), File().c_str()); }
bool Vendor(const wchar_t* name) {
    wchar_t value[16]{};
    GetPrivateProfileStringW(L"gpu", L"vendor", L"", value, 16, File().c_str());
    return wcscmp(value, name) == 0;
}
int g_handle;

}  // namespace

#define FAKE extern "C" __declspec(dllexport)

FAKE int ADL2_Main_Control_Create(void* (*)(int), int, void** context) { *context = &g_handle; return 0; }
FAKE int ADL2_Main_Control_Destroy(void*) { return 0; }
FAKE int ADL2_Adapter_NumberOfAdapters_Get(void*, int* count) { *count = Vendor(L"amd") ? 1 : 0; return 0; }
FAKE int ADL2_Adapter_AdapterInfo_Get(void*, AdlAdapterInfo* info, int bytes) {
    if (bytes < static_cast<int>(sizeof(AdlAdapterInfo))) return -1;
    info->vendorId = 1002;
    info->present = 1;
    lstrcpyA(info->udid, "PCI_TEST_CARD");
    lstrcpyA(info->adapterName, "AMD Radeon RX 7900 XTX");
    wchar_t device[64]{};
    GetPrivateProfileStringW(L"gpu", L"device", L"\\\\.\\DISPLAY1", device, 64, File().c_str());
    WideCharToMultiByte(CP_ACP, 0, device, -1, info->displayName, sizeof(info->displayName), nullptr, nullptr);
    return 0;
}
FAKE int ADL2_Display_DisplayInfo_Get(void*, int, int* count, AdlDisplayInfo** list, int) {
    *count = 1;
    *list = static_cast<AdlDisplayInfo*>(std::calloc(1, sizeof(AdlDisplayInfo)));
    if (*list) (*list)->infoValue = 3;   // Connected and in use.
    return 0;
}
FAKE int ADL2_Display_FreeSyncState_Get(void*, int, int, int* now, int* preferred, int* low, int* high) {
    *now = Get(L"freesync"); *preferred = 4; *low = 48'000'000; *high = 165'000'000;
    return 0;
}
FAKE int ADL2_Display_FreeSyncState_Set(void*, int, int, int value, int) { Set(L"freesync", value); return 0; }
FAKE int ADL2_Chill_Caps_Get(void*, int, int* supported, int* check) { *supported = *check = 1; return 0; }
FAKE int ADL2_CHILL_SettingsX2_Get(void*, int, AdlChillSettings* s) {
    *s = {0, Get(L"chill"), Get(L"chillMin", 60), Get(L"chillMax", 120), 30, 300, 1};
    return 0;
}
FAKE int ADL2_CHILL_SettingsX2_Set(void*, int, AdlChillSettings s, AdlChillChanges, AdlErrorReason*) {
    Set(L"chill", s.enable); Set(L"chillMin", s.minFps); Set(L"chillMax", s.maxFps);
    return 0;
}
FAKE int ADL2_User_Settings_Notify(void*, int, int, int) { return 0; }

FAKE uint32_t ctlInit(CtlInit*, void** handle) { *handle = &g_handle; return 0; }
FAKE uint32_t ctlClose(void*) { return 0; }
FAKE uint32_t ctlEnumerateDevices(void*, uint32_t* count, void** list) {
    *count = Vendor(L"intel") ? 1 : 0;
    if (list && *count) list[0] = &g_handle;
    return 0;
}
FAKE uint32_t ctlEnumerateDisplayOutputs(void*, uint32_t* count, void** list) {
    *count = 1;
    if (list) list[0] = &g_handle;
    return 0;
}
FAKE uint32_t ctlGetIntelArcSyncInfoForMonitor(void*, CtlArcMonitor* m) { m->supported = true; m->minHz = 48; m->maxHz = 165; return 0; }
FAKE uint32_t ctlGetIntelArcSyncProfile(void*, CtlArcProfile* p) { p->profile = Get(L"profile", 4); return 0; }
