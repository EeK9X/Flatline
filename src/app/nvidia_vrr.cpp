#include "nvidia_vrr.h"

#include "../core/gsync.h"

#include <setupapi.h>
#include <devguid.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <map>

namespace spikebuster::nvidia::vrr {
namespace {

std::filesystem::path g_backupFile;

std::wstring DeviceProperty(HDEVINFO set, SP_DEVINFO_DATA& data, DWORD property) {
    wchar_t buffer[2048]{};
    DWORD type = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(set, &data, property, &type, reinterpret_cast<BYTE*>(buffer), sizeof(buffer) - sizeof(wchar_t), nullptr)) return {};
    // REG_MULTI_SZ (hardware ids): the strings are separated by NULs; join them with spaces.
    if (type == REG_MULTI_SZ) {
        std::wstring joined;
        for (const wchar_t* p = buffer; *p; p += wcslen(p) + 1) joined += std::wstring(p) + L" ";
        return joined;
    }
    return buffer;
}

bool IsNvidia(const std::wstring& hardwareIds) {
    std::wstring upper = hardwareIds;
    std::transform(upper.begin(), upper.end(), upper.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    return upper.find(L"VEN_10DE") != std::wstring::npos;
}

// Calls `visit(set, data, adapter)` for each present NVIDIA display adapter.
template <typename Visit>
void ForEachNvidia(Visit visit) {
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA data{sizeof(data)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); ++i) {
        if (!IsNvidia(DeviceProperty(set, data, SPDRP_HARDWAREID))) continue;
        Adapter adapter;
        adapter.name = DeviceProperty(set, data, SPDRP_DEVICEDESC);
        adapter.driverKey = DeviceProperty(set, data, SPDRP_DRIVER);
        wchar_t id[512]{};
        if (SetupDiGetDeviceInstanceIdW(set, &data, id, 511, nullptr)) adapter.instanceId = id;
        if (adapter.driverKey.empty()) continue;
        if (!visit(set, data, adapter)) break;
    }
    SetupDiDestroyDeviceInfoList(set);
}

HKEY OpenDriverKey(HDEVINFO set, SP_DEVINFO_DATA& data, REGSAM access) {
    HKEY key = SetupDiOpenDevRegKey(set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DRV, access);
    return key == INVALID_HANDLE_VALUE ? nullptr : key;
}

std::optional<uint32_t> ReadValue(HKEY key, const wchar_t* name) {
    DWORD type = 0, size = 0;
    BYTE bytes[8]{};
    size = sizeof(bytes);
    if (RegQueryValueExW(key, name, nullptr, &type, bytes, &size) != ERROR_SUCCESS) return std::nullopt;
    // The driver reads a DWORD, or the first four bytes of a 4-byte binary value.
    if ((type == REG_DWORD || type == REG_BINARY) && size >= 4) {
        uint32_t value = 0;
        memcpy(&value, bytes, 4);
        return value;
    }
    return std::nullopt;
}

// Backup: one line per adapter and value, "driverKey|name=absent" or "driverKey|name=0x80000055".
using BackupMap = std::map<std::wstring, std::wstring>;

BackupMap LoadBackup() {
    BackupMap map;
    if (g_backupFile.empty()) return map;
    std::wifstream file(g_backupFile);
    std::wstring line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const auto equals = line.rfind(L'=');
        if (equals == std::wstring::npos || line.find(L'|') == std::wstring::npos) continue;
        map[line.substr(0, equals)] = line.substr(equals + 1);
    }
    return map;
}

bool SaveBackup(const BackupMap& map) {
    std::error_code ec;
    if (map.empty()) { std::filesystem::remove(g_backupFile, ec); return true; }
    std::filesystem::create_directories(g_backupFile.parent_path(), ec);
    const auto temp = g_backupFile.wstring() + L".tmp";
    {
        std::wofstream file(std::filesystem::path(temp), std::ios::trunc);
        if (!file) return false;
        file << L"; Flatline: G-SYNC driver values as they were before Flatline changed them.\n";
        for (const auto& [key, value] : map) file << key << L"=" << value << L"\n";
        if (!file) return false;
    }
    return MoveFileExW(temp.c_str(), g_backupFile.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

std::wstring Hex(uint32_t value) {
    wchar_t text[16]{};
    swprintf_s(text, L"0x%08X", value);
    return text;
}

bool SetOrDelete(HKEY key, const wchar_t* name, const std::optional<uint32_t>& value) {
    if (value) {
        const DWORD dword = *value;
        return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dword), sizeof(dword)) == ERROR_SUCCESS;
    }
    const LSTATUS status = RegDeleteValueW(key, name);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

} // namespace

std::vector<Adapter> FindAdapters() {
    std::vector<Adapter> adapters;
    ForEachNvidia([&](HDEVINFO, SP_DEVINFO_DATA&, const Adapter& adapter) { adapters.push_back(adapter); return true; });
    return adapters;
}

std::optional<uint32_t> Read(const wchar_t* valueName) {
    std::optional<uint32_t> result;
    ForEachNvidia([&](HDEVINFO set, SP_DEVINFO_DATA& data, const Adapter&) {
        if (HKEY key = OpenDriverKey(set, data, KEY_QUERY_VALUE)) {
            result = ReadValue(key, valueName);
            RegCloseKey(key);
        }
        return false;   // The first adapter speaks for all.
    });
    return result;
}

void SetBackupFile(std::filesystem::path file) { g_backupFile = std::move(file); }

bool HasBackup() {
    std::error_code ec;
    return !g_backupFile.empty() && std::filesystem::exists(g_backupFile, ec) && !LoadBackup().empty();
}

bool Write(const wchar_t* valueName, const std::optional<uint32_t>& value, std::wstring& error) {
    auto backup = LoadBackup();
    bool any = false, ok = true;
    ForEachNvidia([&](HDEVINFO set, SP_DEVINFO_DATA& data, const Adapter& adapter) {
        any = true;
        HKEY key = OpenDriverKey(set, data, KEY_QUERY_VALUE | KEY_SET_VALUE);
        if (!key) { ok = false; error = L"Windows didn't let Flatline open the driver settings of " + adapter.name + L"."; return true; }
        const std::wstring entry = adapter.driverKey + L"|" + valueName;
        if (!backup.count(entry)) {
            const auto original = ReadValue(key, valueName);
            backup[entry] = original ? Hex(*original) : L"absent";
            if (!SaveBackup(backup)) { ok = false; error = L"Flatline couldn't save its backup of the driver settings, so nothing was changed."; RegCloseKey(key); return false; }
        }
        if (!SetOrDelete(key, valueName, value)) { ok = false; error = L"Windows didn't accept the change to " + adapter.name + L"."; }
        RegCloseKey(key);
        return true;
    });
    if (!any) { error = L"No NVIDIA graphics card found."; return false; }
    return ok;
}

bool RestoreBackup(std::wstring& error) {
    auto backup = LoadBackup();
    if (backup.empty()) return true;
    ForEachNvidia([&](HDEVINFO set, SP_DEVINFO_DATA& data, const Adapter& adapter) {
        HKEY key = OpenDriverKey(set, data, KEY_QUERY_VALUE | KEY_SET_VALUE);
        if (!key) return true;
        const std::wstring prefix = adapter.driverKey + L"|";
        for (auto it = backup.begin(); it != backup.end();) {
            if (it->first.rfind(prefix, 0) != 0) { ++it; continue; }
            const std::wstring name = it->first.substr(prefix.size());
            if (!core::IsGsyncTweakValue(name)) { it = backup.erase(it); continue; }   // Not one of Flatline's.
            std::optional<uint32_t> original;
            if (it->second != L"absent") {
                try { original = static_cast<uint32_t>(std::stoul(it->second, nullptr, 16)); } catch (...) { ++it; continue; }
            }
            if (SetOrDelete(key, name.c_str(), original)) it = backup.erase(it);
            else ++it;
        }
        RegCloseKey(key);
        return true;
    });
    // Entries for an adapter that is gone (card swapped) can't be restored; drop them.
    std::vector<std::wstring> present;
    ForEachNvidia([&](HDEVINFO, SP_DEVINFO_DATA&, const Adapter& adapter) { present.push_back(adapter.driverKey + L"|"); return true; });
    bool left = false;
    for (auto it = backup.begin(); it != backup.end();) {
        const bool known = std::any_of(present.begin(), present.end(), [&](const std::wstring& p) { return it->first.rfind(p, 0) == 0; });
        if (known) { left = true; ++it; } else it = backup.erase(it);
    }
    SaveBackup(backup);
    if (left) { error = L"Some G-SYNC driver values could not be put back."; return false; }
    return true;
}

bool RestartAdapters(bool& needsReboot, std::wstring& error) {
    needsReboot = false;
    bool any = false, ok = true;
    ForEachNvidia([&](HDEVINFO set, SP_DEVINFO_DATA& data, const Adapter& adapter) {
        any = true;
        SP_PROPCHANGE_PARAMS params{};
        params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
        params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
        params.StateChange = DICS_PROPCHANGE;
        params.Scope = DICS_FLAG_GLOBAL;
        if (!SetupDiSetClassInstallParamsW(set, &data, &params.ClassInstallHeader, sizeof(params)) ||
            !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &data)) {
            ok = false;
            error = L"Windows didn't restart " + adapter.name + L" (error " + std::to_wstring(GetLastError()) + L").";
            return true;
        }
        SP_DEVINSTALL_PARAMS_W install{sizeof(install)};
        if (SetupDiGetDeviceInstallParamsW(set, &data, &install) && (install.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART))) needsReboot = true;
        return true;
    });
    if (!any) { error = L"No NVIDIA graphics card found."; return false; }
    return ok;
}

} // namespace spikebuster::nvidia::vrr
