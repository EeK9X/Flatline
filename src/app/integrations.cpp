#include "integrations.h"

#include "../core/text.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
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

MpoPolicy ReadMpoPolicy() {
    HKEY key{};
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\Dwm", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return MpoPolicy::Enabled; // No override: Windows and the display driver control MPO normally.
    DWORD value{}, type{}, size = sizeof(value);
    const LONG status = RegQueryValueExW(key, L"OverlayTestMode", nullptr, &type, reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    if (status == ERROR_FILE_NOT_FOUND) return MpoPolicy::Enabled;
    if (status != ERROR_SUCCESS || type != REG_DWORD) return MpoPolicy::Unknown;
    return value == 5 ? MpoPolicy::Disabled : MpoPolicy::Enabled;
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
