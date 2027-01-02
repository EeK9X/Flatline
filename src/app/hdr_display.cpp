#include "app/hdr_display.h"
#include "app/updater.h"
#include "core/color_management.h"

#include <dxgi1_6.h>
#include <exdisp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlguid.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <thread>
#include <vector>

namespace spikebuster::hdr {

namespace {

// DisplayConfig path of a monitor: adapter, source (for the calibration
// profile) and target (for the SDR white level).
struct DisplayPath {
    bool found = false;
    LUID adapter{};
    UINT32 sourceId = 0;
    UINT32 targetId = 0;
};

DisplayPath PathOf(HMONITOR monitor) {
    DisplayPath out;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return out;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return out;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) return out;
    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        if (_wcsicmp(source.viewGdiDeviceName, info.szDevice) != 0) continue;
        out.found = true;
        out.adapter = paths[i].sourceInfo.adapterId;
        out.sourceId = paths[i].sourceInfo.id;
        out.targetId = paths[i].targetInfo.id;
        break;
    }
    return out;
}

template <typename T> T DisplayPacket(const DisplayPath& path, int type) {
    T packet{};
    packet.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(type);
    packet.header.size = sizeof(packet);
    packet.header.adapterId = path.adapter;
    packet.header.id = path.targetId;
    return packet;
}

// Windows' "SDR content brightness", in nits (0: unknown).
int SdrWhiteNits(const DisplayPath& path) {
    if (!path.found) return 0;
    struct SdrWhiteLevel {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        ULONG level;   // 1000 = 80 nits.
    };
    auto white = DisplayPacket<SdrWhiteLevel>(path, 11);   // DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL
    if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS || white.level == 0) return 0;
    return static_cast<int>(std::lround(white.level / 1000.0 * 80.0));
}

// 1: a Windows HDR Calibration (advanced color) profile is the display's
// default, 0: none, -1: Windows can't say (before Windows 11).
int Calibrated(const DisplayPath& path) {
    using GetDisplayDefaultFn = HRESULT(WINAPI*)(int scope, LUID adapter, UINT32 source, int type, int subType, LPWSTR* name);
    static GetDisplayDefaultFn getDefault = [] {
        HMODULE mscms = LoadLibraryExW(L"mscms.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return mscms ? reinterpret_cast<GetDisplayDefaultFn>(GetProcAddress(mscms, "ColorProfileGetDisplayDefault")) : nullptr;
    }();
    if (!getDefault || !path.found) return -1;
    constexpr int kScopeSystemWide = 0, kScopeCurrentUser = 1;   // WCS_PROFILE_MANAGEMENT_SCOPE
    constexpr int kTypeIcc = 0;                                  // CPT_ICC
    constexpr int kSubTypeExtendedDisplay = 8;                   // CPST_EXTENDED_DISPLAY_COLOR_MODE: the HDR profile.
    for (int scope : {kScopeCurrentUser, kScopeSystemWide}) {
        LPWSTR name = nullptr;
        const HRESULT hr = getDefault(scope, path.adapter, path.sourceId, kTypeIcc, kSubTypeExtendedDisplay, &name);
        const bool found = SUCCEEDED(hr) && name && name[0];
        if (name) LocalFree(name);
        if (found) return 1;
    }
    return 0;
}

std::wstring ReadRegString(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buffer[2048]{};
    DWORD size = sizeof(buffer) - sizeof(wchar_t);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return {};
    return buffer;
}

// Windows 11 24H2 (build 26100) names, not in every SDK's wingdi.h yet.
constexpr int kGetAdvancedColorInfo2 = 15;   // DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2
constexpr int kSetHdrState = 16;             // DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE
constexpr int kSetWcgState = 17;             // DISPLAYCONFIG_DEVICE_INFO_SET_WCG_STATE
struct AdvancedColorInfo2 {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 value;   // Bit 0 advanced color supported, 1 active, 3 limited by policy, 4 HDR supported, 5 HDR turned on by the user, 7 "Automatically manage color for apps".
    UINT32 colorEncoding, bitsPerColorChannel, activeColorMode;   // Mode: 0 SDR, 1 wide color, 2 HDR.
};
struct SetStateInfo {   // For kSetHdrState and kSetWcgState.
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 value;   // Bit 0: on.
};

DWORD WindowsBuild() {
    static const DWORD build = [] {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW v{sizeof(v)};
        const auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
        return fn && fn(&v) == 0 ? v.dwBuildNumber : 0ul;
    }();
    return build;
}

bool HdrSupported(const DisplayPath& path) {
    if (!path.found) return false;
    if (WindowsBuild() >= 26100) {
        auto info = DisplayPacket<AdvancedColorInfo2>(path, kGetAdvancedColorInfo2);
        if (DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS) return (info.value >> 4) & 1;
    }
    auto info = DisplayPacket<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO>(path, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO);
    // Wide color enforced: automatic color management on a display without HDR.
    return DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS && info.advancedColorSupported && !info.wideColorEnforced && !info.advancedColorForceDisabled;
}

// FLATLINE_TEST_HDR (tests only, core/test_switches.h): a file with "on" or "off" in it stands in for the display.
std::wstring TestDisplay() { return updater::TestSwitchPath(L"FLATLINE_TEST_HDR"); }

// "Automatically manage color for apps" of one display. In tests a file beside FLATLINE_TEST_HDR's stands in: every
// change adds a 1 or a 0 to it, and the last one is the setting.
class WindowsColorDisplay final : public core::ColorDisplay {
public:
    explicit WindowsColorDisplay(const DisplayPath& path) : m_path(path) {}
    core::ColorState Read() override {
        if (const auto test = TestDisplay(); !test.empty()) {
            std::string hdr, changes;
            std::ifstream(std::filesystem::path(test)) >> hdr;
            std::ifstream(std::filesystem::path(test + L".colors")) >> changes;
            return {hdr == "on", changes.ends_with('1')};
        }
        if (WindowsBuild() < 26100) return {};
        auto info = DisplayPacket<AdvancedColorInfo2>(m_path, kGetAdvancedColorInfo2);
        if (DisplayConfigGetDeviceInfo(&info.header) != ERROR_SUCCESS) return {};
        return {info.activeColorMode == 2, ((info.value >> 7) & 1) != 0};
    }
    void SetManaged(bool on) override {
        if (const auto test = TestDisplay(); !test.empty()) {
            std::ofstream(std::filesystem::path(test + L".colors"), std::ios::app) << (on ? '1' : '0');
            return;
        }
        auto state = DisplayPacket<SetStateInfo>(m_path, kSetWcgState);
        state.value = on ? 1u : 0u;
        DisplayConfigSetDeviceInfo(&state.header);
    }
    void Wait(int milliseconds) override { Sleep(static_cast<DWORD>(milliseconds)); }

private:
    DisplayPath m_path;
};

std::thread g_colorThread;
std::atomic<bool> g_colorBusy{false};

HMONITOR OrPrimary(HMONITOR monitor) { return monitor ? monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY); }

} // namespace

namespace {

bool AskForHdr(const DisplayPath& path, bool on) {
    if (const auto test = TestDisplay(); !test.empty()) {
        std::ofstream out(std::filesystem::path(test), std::ios::trunc);
        out << (on ? "on" : "off");
        return out.good();
    }
    if (!path.found) return false;
    if (WindowsBuild() >= 26100) {
        // The older call switches "advanced color", which isn't HDR while automatic color management is on.
        auto state = DisplayPacket<SetStateInfo>(path, kSetHdrState);
        state.value = on ? 1u : 0u;
        return DisplayConfigSetDeviceInfo(&state.header) == ERROR_SUCCESS;
    }
    auto state = DisplayPacket<DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE>(path, DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE);
    state.enableAdvancedColor = on ? 1u : 0u;
    return DisplayConfigSetDeviceInfo(&state.header) == ERROR_SUCCESS;
}

} // namespace

bool SetWindowsHdr(HMONITOR monitor, bool on) {
    FinishColors();
    if (!AskForHdr(PathOf(OrPrimary(monitor)), on)) return false;
    if (!on) ReapplyColors(monitor);
    return true;
}

// 2.19: whether the setting is on is only read once HDR is off (core/color_management.h): what Windows says about it
// while HDR is on isn't documented.
void ReapplyColors(HMONITOR monitor) {
    FinishColors();
    if (TestDisplay().empty() && WindowsBuild() < 26100) return;
    g_colorBusy = true;
    g_colorThread = std::thread([path = PathOf(OrPrimary(monitor))] {   // A display can take seconds to change.
        WindowsColorDisplay display(path);
        core::ReapplyColorManagement(display);
        g_colorBusy = false;
    });
}

std::wstring ColorReport(HMONITOR monitor) {
    if (WindowsBuild() < 26100) return {};
    auto info = DisplayPacket<AdvancedColorInfo2>(PathOf(OrPrimary(monitor)), kGetAdvancedColorInfo2);
    if (DisplayConfigGetDeviceInfo(&info.header) != ERROR_SUCCESS) return {};
    return std::wstring(info.activeColorMode == 2 ? L"HDR" : info.activeColorMode == 1 ? L"wide" : L"SDR") +
           L", Automatically manage color for apps: " + ((info.value >> 7) & 1 ? L"on" : L"off") + L", flags " + std::to_wstring(info.value);
}

bool TestDisplayOn() {
    std::string state;
    if (const auto test = TestDisplay(); !test.empty()) std::ifstream(std::filesystem::path(test)) >> state;
    return state == "on";
}

bool ColorsBusy() { return g_colorBusy; }

void FinishColors() {
    if (g_colorThread.joinable()) g_colorThread.join();
}

core::HdrDisplayFacts ReadDisplay(HMONITOR monitor) {
    core::HdrDisplayFacts facts;
    if (const auto test = TestDisplay(); !test.empty()) {
        std::string state;
        int slowMs = 0;   // A real display can take this long to answer after HDR changed.
        std::ifstream(std::filesystem::path(test)) >> state >> slowMs;
        if (slowMs > 0) Sleep(static_cast<DWORD>((std::min)(slowMs, 2000)));
        facts.known = facts.hdrSupported = true;
        facts.hdrOn = state == "on";
        return facts;
    }
    monitor = OrPrimary(monitor);
    IDXGIFactory1* factory = nullptr;
    // dxgi.dll is loaded on first use, as the motion test pattern does: Flatline doesn't link it.
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    static CreateFactoryFn create = [] {
        HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return dxgi ? reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    }();
    if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return facts;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; !facts.known && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; !facts.known && adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            IDXGIOutput6* output6 = nullptr;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6))) && output6 &&
                SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor) {
                facts.known = true;
                facts.hdrOn = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                facts.peakNits = static_cast<int>(std::lround(desc.MaxLuminance));
                facts.fullFrameNits = static_cast<int>(std::lround(desc.MaxFullFrameLuminance));
                facts.blackNits = desc.MinLuminance;
            }
            if (output6) output6->Release();
            output->Release();
        }
        adapter->Release();
    }
    factory->Release();
    if (!facts.known) return facts;
    const DisplayPath path = PathOf(monitor);
    facts.hdrSupported = facts.hdrOn || HdrSupported(path);
    facts.sdrWhiteNits = facts.hdrOn ? SdrWhiteNits(path) : 0;
    facts.calibrated = facts.hdrOn ? Calibrated(path) : -1;
    return facts;
}

bool AutoHdrGlobalOn() {
    return core::AutoHdrGlobalOn(ReadRegString(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", L"DirectXUserGlobalSettings"));
}

bool AutoHdrForcedFor(const std::wstring& exePath) {
    if (exePath.empty()) return false;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Direct3D", 0, KEY_READ, &root) != ERROR_SUCCESS) return false;
    bool forced = false;
    wchar_t name[256];
    for (DWORD i = 0; !forced; ++i) {
        DWORD length = static_cast<DWORD>(std::size(name));
        if (RegEnumKeyExW(root, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        if (_wcsnicmp(name, L"Application", 11) != 0) continue;
        if (_wcsicmp(ReadRegString(root, name, L"Name").c_str(), exePath.c_str()) != 0) continue;
        forced = core::AutoHdrForcedFor(ReadRegString(root, name, L"D3DBehaviors"));
    }
    RegCloseKey(root);
    return forced;
}

namespace {

// Opens `target` through the desktop's Explorer, so a browser starts without
// Flatline's administrator rights (Raymond Chen's ShellWindows method).
bool OpenThroughDesktop(const std::wstring& target) {
    bool ok = false;
    IShellWindows* windows = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))) || !windows) return false;
    VARIANT none{};
    VariantInit(&none);
    long desktopHwnd = 0;
    IDispatch* desktop = nullptr;
    if (SUCCEEDED(windows->FindWindowSW(&none, &none, SWC_DESKTOP, &desktopHwnd, SWFO_NEEDDISPATCH, &desktop)) && desktop) {
        IServiceProvider* services = nullptr;
        IShellBrowser* browser = nullptr;
        IShellView* view = nullptr;
        IDispatch* background = nullptr;
        IShellFolderViewDual* folderView = nullptr;
        IDispatch* application = nullptr;
        IShellDispatch2* shell = nullptr;
        if (SUCCEEDED(desktop->QueryInterface(IID_PPV_ARGS(&services))) &&
            SUCCEEDED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) &&
            SUCCEEDED(browser->QueryActiveShellView(&view)) &&
            SUCCEEDED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) &&
            SUCCEEDED(background->QueryInterface(IID_PPV_ARGS(&folderView))) &&
            SUCCEEDED(folderView->get_Application(&application)) &&
            SUCCEEDED(application->QueryInterface(IID_PPV_ARGS(&shell)))) {
            BSTR file = SysAllocString(target.c_str());
            ok = file && SUCCEEDED(shell->ShellExecute(file, none, none, none, none));
            if (file) SysFreeString(file);
        }
        for (IUnknown* item : {static_cast<IUnknown*>(shell), static_cast<IUnknown*>(application), static_cast<IUnknown*>(folderView),
                               static_cast<IUnknown*>(background), static_cast<IUnknown*>(view), static_cast<IUnknown*>(browser),
                               static_cast<IUnknown*>(services)})
            if (item) item->Release();
        desktop->Release();
    }
    windows->Release();
    return ok;
}

} // namespace

bool OpenLink(const std::wstring& url) {
    // Only these links: a list row can't make Flatline run a file.
    if (url.rfind(L"https://", 0) != 0 && url.rfind(L"ms-windows-store://", 0) != 0 && url.rfind(L"ms-settings:", 0) != 0) return false;
    return OpenThroughDesktop(url);
}

bool OpenTextFile(const std::filesystem::path& file) {
    return file.extension() == L".txt" && OpenThroughDesktop(file.wstring());
}

} // namespace spikebuster::hdr
