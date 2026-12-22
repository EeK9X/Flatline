#include "integrations.h"

#include "../core/presentation.h"
#include "../core/text.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <vector>

namespace spikebuster {
namespace {

std::filesystem::path LocalDataPath(const wchar_t* leaf) {
    std::array<wchar_t, 32768> buffer{};
    const DWORD count = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    std::filesystem::path base = count && count < buffer.size() ? buffer.data() : L".";
    return base / L"Flatline" / leaf;
}

} // namespace

TelemetryValues ReadAdapterTelemetry(DWORD processId) {
    if (!processId) return {};
    const auto path = LocalDataPath(L"adapter-telemetry.ini");
    std::error_code ec;
    const auto modified = std::filesystem::last_write_time(path, ec);
    if (ec) return {};
    const auto age = std::chrono::duration<double>(std::filesystem::file_time_type::clock::now() - modified).count();
    if (!core::IsAdapterRecordFresh(age)) return {};
    std::wifstream file(path);
    std::wstringstream text;
    text << file.rdbuf();
    return core::ParseAdapterTelemetry(text.str(), processId);
}

// Read only. With neither value there, Windows and the display driver control MPO.
MpoSetting ReadMpoPolicy() {
    bool unreadable = false;
    const auto read = [&](const wchar_t* key, const wchar_t* name) -> std::optional<uint32_t> {
        DWORD value{}, size = sizeof(value);
        const LONG status = RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
        if (status == ERROR_SUCCESS) return value;
        if (status != ERROR_FILE_NOT_FOUND) unreadable = true;
        return std::nullopt;
    };
    const auto disableOverlays = read(L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"DisableOverlays");
    const auto overlayTestMode = read(L"SOFTWARE\\Microsoft\\Windows\\Dwm", L"OverlayTestMode");
    MpoSetting result;
    result.offSetting = core::MpoOffSetting(disableOverlays, overlayTestMode);
    result.policy = !result.offSetting.empty() ? MpoPolicy::Disabled : unreadable ? MpoPolicy::Unknown : MpoPolicy::Enabled;
    return result;
}

std::wstring JsonEscape(const std::wstring& value) {
    std::wstring out;
    for (wchar_t c : value) {
        switch (c) {
        case L'\\': out += L"\\\\"; break;
        case L'\"': out += L"\\\""; break;
        case L'\n': out += L"\\n"; break;
        case L'\r': out += L"\\r"; break;
        case L'\t': out += L"\\t"; break;
        default: if (c >= 0x20) out += c; break;
        }
    }
    return out;
}

} // namespace spikebuster
