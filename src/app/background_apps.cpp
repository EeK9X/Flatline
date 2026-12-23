#include "background_apps.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>

#pragma comment(lib, "advapi32.lib")

namespace spikebuster::bgapps {
namespace {

using Kind = core::BackgroundChange::Kind;

struct ScHandle {
    SC_HANDLE h = nullptr;
    explicit ScHandle(SC_HANDLE handle) : h(handle) {}
    ~ScHandle() { if (h) CloseServiceHandle(h); }
    ScHandle(const ScHandle&) = delete;
    ScHandle& operator=(const ScHandle&) = delete;
};

struct RunKey { const wchar_t* where; HKEY root; const wchar_t* run; const wchar_t* approved; REGSAM view; };
const RunKey kRunKeys[]{
    {L"HKCU", HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run", KEY_WOW64_64KEY},
    {L"HKLM", HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run", KEY_WOW64_64KEY},
    {L"HKLM32", HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run32", KEY_WOW64_32KEY},
};

const RunKey* FindRunKey(const std::wstring& where) {
    for (const auto& k : kRunKeys) if (where == k.where) return &k;
    return nullptr;
}

bool ReadApproved(const RunKey& key, const std::wstring& name, std::vector<unsigned char>& data) {
    HKEY handle = nullptr;
    if (RegOpenKeyExW(key.root, key.approved, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &handle) != ERROR_SUCCESS) return false;
    DWORD type = 0, size = 0;
    bool ok = RegQueryValueExW(handle, name.c_str(), nullptr, &type, nullptr, &size) == ERROR_SUCCESS && type == REG_BINARY && size > 0 && size <= 64;
    if (ok) {
        data.resize(size);
        ok = RegQueryValueExW(handle, name.c_str(), nullptr, &type, data.data(), &size) == ERROR_SUCCESS;
        data.resize(size);
    }
    RegCloseKey(handle);
    return ok;
}

LSTATUS WriteApproved(const RunKey& key, const std::wstring& name, const std::vector<unsigned char>* data) {
    HKEY handle = nullptr;
    LSTATUS status = RegCreateKeyExW(key.root, key.approved, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &handle, nullptr);
    if (status != ERROR_SUCCESS) return status;
    if (data) status = RegSetValueExW(handle, name.c_str(), 0, REG_BINARY, data->data(), static_cast<DWORD>(data->size()));
    else {
        status = RegDeleteValueW(handle, name.c_str());
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(handle);
    return status;
}

bool ServiceConfig(SC_HANDLE service, DWORD& startType, std::wstring& path, bool& delayed) {
    DWORD needed = 0;
    QueryServiceConfigW(service, nullptr, 0, &needed);
    if (!needed) return false;
    std::vector<BYTE> buffer(needed);
    auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
    if (!QueryServiceConfigW(service, config, needed, &needed)) return false;
    startType = config->dwStartType;
    path = config->lpBinaryPathName ? config->lpBinaryPathName : L"";
    SERVICE_DELAYED_AUTO_START_INFO info{};
    delayed = QueryServiceConfig2W(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, reinterpret_cast<BYTE*>(&info), sizeof(info), &needed) && info.fDelayedAutostart;
    return true;
}

// The command of an entry in a Run key; empty when there is no such entry.
std::wstring RunCommand(const RunKey& key, const std::wstring& name) {
    HKEY handle = nullptr;
    if (RegOpenKeyExW(key.root, key.run, 0, KEY_QUERY_VALUE | key.view, &handle) != ERROR_SUCCESS) return {};
    std::wstring command(4097, L'\0');
    DWORD type = 0, size = 4096 * sizeof(wchar_t);
    const bool ok = RegQueryValueExW(handle, name.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(command.data()), &size) == ERROR_SUCCESS &&
                    (type == REG_SZ || type == REG_EXPAND_SZ);
    RegCloseKey(handle);
    command.resize(ok ? wcsnlen(command.c_str(), command.size()) : 0);
    return command;
}

bool WaitForState(SC_HANDLE service, DWORD state, DWORD timeoutMs) {
    const ULONGLONG until = GetTickCount64() + timeoutMs;
    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    while (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status), sizeof(status), &needed)) {
        if (status.dwCurrentState == state) return true;
        if (GetTickCount64() > until) return false;
        Sleep(200);
    }
    return false;
}

std::wstring Code(DWORD error) { return L" (error " + std::to_wstring(error) + L")"; }

} // namespace

std::vector<FoundApp> Find(const std::vector<core::BackgroundChange>& note) {
    std::map<std::wstring, FoundApp> apps;
    // Services, by the program they run.
    ScHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE));
    if (manager.h) {
        DWORD needed = 0, count = 0, resume = 0;
        EnumServicesStatusExW(manager.h, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, nullptr, 0, &needed, &count, &resume, nullptr);
        std::vector<BYTE> buffer(needed + 4096);
        resume = 0;
        if (EnumServicesStatusExW(manager.h, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, buffer.data(), static_cast<DWORD>(buffer.size()), &needed, &count, &resume, nullptr)) {
            const auto* list = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
            for (DWORD i = 0; i < count; ++i) {
                ScHandle service(OpenServiceW(manager.h, list[i].lpServiceName, SERVICE_QUERY_CONFIG));
                if (!service.h) continue;
                DWORD startType = 0;
                std::wstring path;
                bool delayed = false;
                if (!ServiceConfig(service.h, startType, path, delayed)) continue;
                const auto app = core::BackgroundAppFromCommand(path);
                if (!app || startType < SERVICE_AUTO_START) continue;   // Never drivers.
                const bool running = list[i].ServiceStatusProcess.dwCurrentState != SERVICE_STOPPED;
                auto& a = apps[*app];
                a.app = *app;
                a.parts.push_back({Kind::Service, list[i].lpServiceName, L"", list[i].lpDisplayName ? list[i].lpDisplayName : list[i].lpServiceName,
                                   startType == SERVICE_AUTO_START || running});
            }
        }
    }
    // Startup entries (Task Manager's Startup apps).
    for (const auto& key : kRunKeys) {
        HKEY handle = nullptr;
        if (RegOpenKeyExW(key.root, key.run, 0, KEY_QUERY_VALUE | key.view, &handle) != ERROR_SUCCESS) continue;
        for (DWORD i = 0;; ++i) {
            wchar_t name[512];
            DWORD nameSize = 512, type = 0, dataSize = 0;
            const LSTATUS status = RegEnumValueW(handle, i, name, &nameSize, nullptr, &type, nullptr, &dataSize);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || dataSize > 8192) continue;
            std::wstring command(dataSize / sizeof(wchar_t) + 1, L'\0');
            nameSize = 512;
            DWORD size = dataSize;
            if (RegEnumValueW(handle, i, name, &nameSize, nullptr, &type, reinterpret_cast<BYTE*>(command.data()), &size) != ERROR_SUCCESS) continue;
            command.resize(wcsnlen(command.c_str(), command.size()));
            const auto app = core::BackgroundAppFromCommand(command);
            if (!app) continue;
            std::vector<unsigned char> approved;
            const bool off = ReadApproved(key, name, approved) && core::StartupApprovedIsOff(approved);
            auto& a = apps[*app];
            a.app = *app;
            a.parts.push_back({Kind::Startup, name, key.where, name, !off});
        }
        RegCloseKey(handle);
    }
    std::vector<FoundApp> out;
    for (auto& [name, app] : apps) {
        app.stoppedByFlatline = std::any_of(note.begin(), note.end(), [&](const core::BackgroundChange& c) { return c.app == app.app; });
        out.push_back(app);
    }
    // Apps in the note but no longer found (uninstalled since) still get a Restore.
    for (const auto& c : note)
        if (std::none_of(out.begin(), out.end(), [&](const FoundApp& a) { return a.app == c.app; })) out.push_back({c.app, {}, true});
    std::stable_sort(out.begin(), out.end(), [](const FoundApp& a, const FoundApp& b) { return a.stoppedByFlatline > b.stoppedByFlatline; });
    return out;
}

bool Stop(const FoundApp& app, std::vector<core::BackgroundChange>& note, std::wstring& summary, std::wstring& error) {
    bool ok = true;
    ScHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    for (const auto& part : app.parts) {
        if (!part.on) continue;   // Already off: left as the user set it.
        if (!core::NoteSafe(part.name) || !core::NoteSafe(app.app)) continue;   // Couldn't be put back: never changed.
        const bool noted = std::any_of(note.begin(), note.end(), [&](const core::BackgroundChange& c) { return c.kind == part.kind && c.name == part.name && c.where == part.where; });
        if (part.kind == Kind::Service) {
            if (!manager.h) { ok = false; error = L"Windows didn't allow Flatline to change services."; continue; }
            ScHandle service(OpenServiceW(manager.h, part.name.c_str(), SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_STOP | SERVICE_QUERY_STATUS));
            if (!service.h) { ok = false; error = L"Couldn't open the service " + part.display + Code(GetLastError()) + L"."; continue; }
            DWORD startType = 0;
            std::wstring path;
            bool delayed = false;
            if (!ServiceConfig(service.h, startType, path, delayed)) { ok = false; continue; }
            SERVICE_STATUS_PROCESS status{};
            DWORD needed = 0;
            const bool running = QueryServiceStatusEx(service.h, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status), sizeof(status), &needed) &&
                                 status.dwCurrentState != SERVICE_STOPPED;
            if (!noted) note.push_back({Kind::Service, app.app, part.name, L"", startType, delayed ? L"delayed" : L"", running});
            if (startType == SERVICE_AUTO_START && !ChangeServiceConfigW(service.h, SERVICE_NO_CHANGE, SERVICE_DEMAND_START, SERVICE_NO_CHANGE,
                                                                          nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
                ok = false; error = L"Couldn't set " + part.display + L" to Manual" + Code(GetLastError()) + L"."; continue;
            }
            if (running) {
                SERVICE_STATUS stop{};
                if (!ControlService(service.h, SERVICE_CONTROL_STOP, &stop) && GetLastError() != ERROR_SERVICE_NOT_ACTIVE) {
                    ok = false; error = L"Couldn't stop " + part.display + Code(GetLastError()) + L". It starts as Manual from the next restart."; 
                } else if (!WaitForState(service.h, SERVICE_STOPPED, 8000)) {
                    error = part.display + L" is still stopping.";
                }
            }
            summary += L"• " + part.display + L": set to Manual" + (running ? L" and stopped" : L"") + L"\n";
        } else {
            const RunKey* key = FindRunKey(part.where);
            if (!key) continue;
            std::vector<unsigned char> before;
            const bool had = ReadApproved(*key, part.name, before);
            if (!noted) note.push_back({Kind::Startup, app.app, part.name, part.where, had ? 1u : 0u, had ? core::ToHex(before) : L"", false});
            std::vector<unsigned char> off(12, 0);
            off[0] = 3;
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            memcpy(off.data() + 4, &now, sizeof(now));
            const LSTATUS status = WriteApproved(*key, part.name, &off);
            if (status != ERROR_SUCCESS) { ok = false; error = L"Couldn't turn off the startup entry " + part.name + Code(static_cast<DWORD>(status)) + L"."; continue; }
            summary += L"• " + part.display + L": no longer starts with Windows\n";
        }
    }
    return ok;
}

bool Restore(const std::wstring& app, std::vector<core::BackgroundChange>& note, std::wstring& summary, std::wstring& error) {
    bool ok = true;
    ScHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    std::vector<core::BackgroundChange> kept;
    for (const auto& c : note) {
        if (!app.empty() && c.app != app) { kept.push_back(c); continue; }
        bool done = true;
        if (c.kind == Kind::Service) {
            ScHandle service(manager.h ? OpenServiceW(manager.h, c.name.c_str(), SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_QUERY_STATUS) : nullptr);
            if (!service.h) {
                if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) { summary += L"• " + c.name + L": no longer installed\n"; continue; }
                done = false; error = L"Couldn't open the service " + c.name + Code(GetLastError()) + L".";
            } else {
                DWORD startType = 0;
                std::wstring path;
                bool delayed = false;
                if (!ServiceConfig(service.h, startType, path, delayed)) { ok = false; error = L"Couldn't read the service " + c.name + L"."; kept.push_back(c); continue; }
                if (!core::UndoMayChange(path)) {   // Not one Flatline stops: said once, and the note goes.
                    ok = false;
                    error = L"The service " + c.name + L" now runs a program Flatline doesn't know, so Flatline left it as it is. You can set how it starts in Windows' Services app.";
                    continue;
                }
                if (!ChangeServiceConfigW(service.h, SERVICE_NO_CHANGE, c.before, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
                    done = false; error = L"Couldn't restore " + c.name + Code(GetLastError()) + L".";
                } else {
                    if (c.beforeData == L"delayed") {
                        SERVICE_DELAYED_AUTO_START_INFO info{TRUE};
                        ChangeServiceConfig2W(service.h, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &info);
                    }
                    if (c.wasRunning && !StartServiceW(service.h, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
                        error = c.name + L" was restored but didn't start; it starts with Windows again.";
                    summary += L"• " + c.name + L": restored" + (c.wasRunning ? L" and started" : L"") + L"\n";
                }
            }
        } else {
            const RunKey* key = FindRunKey(c.where);
            const std::wstring command = key ? RunCommand(*key, c.name) : std::wstring();
            if (!command.empty() && !core::UndoMayChange(command)) {
                ok = false;
                error = L"The startup entry " + c.name + L" now starts a program Flatline doesn't know, so Flatline left it off. You can turn it on in Task Manager > Startup apps.";
                continue;
            }
            if (key) {
                const auto before = core::FromHex(c.beforeData);
                const LSTATUS status = WriteApproved(*key, c.name, c.before && !before.empty() ? &before : nullptr);
                if (status != ERROR_SUCCESS) { done = false; error = L"Couldn't turn the startup entry " + c.name + L" back on" + Code(static_cast<DWORD>(status)) + L"."; }
                else summary += L"• " + c.name + L": starts with Windows again\n";
            }
        }
        if (!done) { ok = false; kept.push_back(c); }
    }
    note = kept;
    return ok;
}

} // namespace spikebuster::bgapps
