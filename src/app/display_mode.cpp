#include "display_mode.h"

#include <algorithm>

namespace spikebuster::display {

std::wstring DeviceOf(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return {};
    return info.szDevice;
}

namespace {
bool Current(const std::wstring& device, DEVMODEW& mode) {
    mode = DEVMODEW{};
    mode.dmSize = sizeof(mode);
    return !device.empty() && EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &mode) != FALSE;
}

// The mode at the current resolution and color depth closest to `hz` (exact first, then hz - 1).
bool Find(const std::wstring& device, int hz, DEVMODEW& found) {
    DEVMODEW now{};
    if (!Current(device, now)) return false;
    bool have = false;
    for (DWORD i = 0;; ++i) {
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(device.c_str(), i, &mode)) break;
        if (mode.dmPelsWidth != now.dmPelsWidth || mode.dmPelsHeight != now.dmPelsHeight || mode.dmBitsPerPel != now.dmBitsPerPel) continue;
        if (mode.dmDisplayFlags & DM_INTERLACED) continue;
        const int rate = static_cast<int>(mode.dmDisplayFrequency);
        if (rate == hz) { found = mode; return true; }
        if (rate == hz - 1 && !have) { found = mode; have = true; }
    }
    return have;
}
} // namespace

int CurrentRefresh(const std::wstring& device) {
    DEVMODEW mode{};
    return Current(device, mode) && mode.dmDisplayFrequency > 1 ? static_cast<int>(mode.dmDisplayFrequency) : 0;
}

bool HasRefresh(const std::wstring& device, int hz) {
    DEVMODEW mode{};
    return Find(device, hz, mode);
}

int TopRefresh(const std::wstring& device) {
    DEVMODEW now{};
    if (!Current(device, now)) return 0;
    DWORD top = now.dmDisplayFrequency;
    for (DWORD i = 0;; ++i) {
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(device.c_str(), i, &mode)) break;
        if (mode.dmPelsWidth == now.dmPelsWidth && mode.dmPelsHeight == now.dmPelsHeight) top = std::max(top, mode.dmDisplayFrequency);
    }
    return top > 1 ? static_cast<int>(top) : 0;
}

std::wstring ModelId(const std::wstring& device) {
    DISPLAY_DEVICEW monitor{sizeof(monitor)};
    return !device.empty() && EnumDisplayDevicesW(device.c_str(), 0, &monitor, 0) ? monitor.DeviceID : L"";
}

bool SwitchRefresh(const std::wstring& device, int hz, std::wstring& error) {
    DEVMODEW mode{};
    if (!Find(device, hz, mode)) { error = L"the display has no " + std::to_wstring(hz) + L" Hz mode at this resolution"; return false; }
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    const LONG result = ChangeDisplaySettingsExW(device.c_str(), &mode, nullptr, CDS_FULLSCREEN, nullptr);
    if (result == DISP_CHANGE_SUCCESSFUL) return true;
    error = L"Windows refused the change (" + std::to_wstring(result) + L")";
    return false;
}

void RestoreRefresh(const std::wstring& device) {
    if (!device.empty()) ChangeDisplaySettingsExW(device.c_str(), nullptr, nullptr, 0, nullptr);
}

} // namespace spikebuster::display
