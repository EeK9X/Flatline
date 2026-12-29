#include "nvidia_drs.h"

#include <nvapi.h>
#include <NvApiDriverSettings.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cwchar>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <thread>

#include "../core/limiter_store.h"
#include "../core/motion.h"
#include "../core/settings_file.h"
#include "../core/upscaler.h"

namespace spikebuster::nvidia {
namespace {

static_assert(sizeof(wchar_t) == sizeof(NvU16), "NVAPI strings are UTF-16");

std::mutex g_mutex;               // Queue, results, driver info.
std::condition_variable g_wake;
std::mutex g_nvMutex;             // Serializes every NVAPI call.
std::thread g_thread;
bool g_stop = false;
HWND g_window{};
UINT g_message{};
std::filesystem::path g_backupPath;
DriverInfo g_driver;
bool g_nvTried = false;
bool g_nvOk = false;

struct Request {
    DrsResult::Kind kind;
    std::wstring exe;
    int fps = 0;
    std::wstring path;   // Read: the game's full path.
};
std::deque<Request> g_queue;
std::vector<DrsResult> g_results;

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------

void ToNv(NvAPI_UnicodeString out, const std::wstring& text) {
    std::memset(out, 0, sizeof(NvAPI_UnicodeString));
    const size_t count = std::min<size_t>(text.size(), NVAPI_UNICODE_STRING_MAX - 1);
    std::memcpy(out, text.data(), count * sizeof(NvU16));
}

std::wstring FromNv(const NvAPI_UnicodeString text) { return reinterpret_cast<const wchar_t*>(text); }

std::wstring StatusText(NvAPI_Status status) {
    NvAPI_ShortString text{};
    NvAPI_GetErrorMessage(status, text);
    std::wstring out;
    for (const char* p = text; *p; ++p) out += static_cast<wchar_t>(static_cast<unsigned char>(*p));
    if (out.empty()) out = L"NVAPI error";
    return out + L" (" + std::to_wstring(static_cast<int>(status)) + L")";
}

std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(0, bytes)), '\0');
    if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), bytes, nullptr, nullptr);
    return out;
}

std::wstring FromUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int chars = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(0, chars)), L'\0');
    if (chars > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), chars);
    return out;
}

// ---------------------------------------------------------------------------
// Backup file (UTF-8, written atomically)
// ---------------------------------------------------------------------------

// Fixed refresh for apps keeps its own file next to the cap backup. Each app has two
// entries: "<exe>" for VRR_APP_OVERRIDE and "<exe>:request" for VRR_APP_OVERRIDE_REQUEST_STATE.
std::filesystem::path FixedBackupPath() { return g_backupPath.parent_path() / L"fixed-refresh-backup.ini"; }
constexpr const wchar_t* kRequestSuffix = L":request";

core::DriverBackup LoadBackup(const std::filesystem::path& path);
bool SaveBackup(const core::DriverBackup& backup, const std::filesystem::path& path);
core::DriverBackup LoadBackup() { return LoadBackup(g_backupPath); }
bool SaveBackup(const core::DriverBackup& backup) { return SaveBackup(backup, g_backupPath); }

core::DriverBackup LoadBackup(const std::filesystem::path& path) {
    core::DriverBackup backup;
    std::ifstream file(path, std::ios::binary);
    if (!file) return backup;
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::wistringstream text(FromUtf8(bytes));
    backup.Read(text);
    return backup;
}

bool SaveBackup(const core::DriverBackup& backup, const std::filesystem::path& path) {
    std::error_code ec;
    if (backup.Empty()) {
        std::filesystem::remove(path, ec);
        return !std::filesystem::exists(path, ec);
    }
    std::wostringstream text;
    backup.Write(text);
    return core::WriteWholeFile(path, ToUtf8(text.str()));
}

// ---------------------------------------------------------------------------
// NVAPI
// ---------------------------------------------------------------------------

// Call with g_nvMutex held.
bool EnsureNvapi(std::wstring& error) {
    if (!g_nvTried) {
        g_nvTried = true;
        DriverInfo info;
        info.checked = true;
        const NvAPI_Status status = NvAPI_Initialize();
        if (status == NVAPI_OK) {
            NvU32 version = 0;
            NvAPI_ShortString branch{};
            if (NvAPI_SYS_GetDriverAndBranchVersion(&version, branch) == NVAPI_OK && version) {
                const unsigned minor = version % 100;
                info.version = std::to_wstring(version / 100) + (minor < 10 ? L".0" : L".") + std::to_wstring(minor);
            }
            info.available = true;
            g_nvOk = true;
        } else {
            info.error = status == NVAPI_LIBRARY_NOT_FOUND || status == NVAPI_NVIDIA_DEVICE_NOT_FOUND
                ? L"No NVIDIA driver found. The driver cap needs an NVIDIA GPU."
                : L"The NVIDIA driver did not respond: " + StatusText(status);
        }
        std::lock_guard lock(g_mutex);
        g_driver = info;
    }
    if (!g_nvOk) {
        std::lock_guard lock(g_mutex);
        error = g_driver.error;
    }
    return g_nvOk;
}

class Session {
public:
    ~Session() { if (m_handle) NvAPI_DRS_DestroySession(m_handle); }
    NvAPI_Status Open() {
        NvAPI_Status status = NvAPI_DRS_CreateSession(&m_handle);
        if (status != NVAPI_OK) { m_handle = nullptr; return status; }
        return NvAPI_DRS_LoadSettings(m_handle);
    }
    NvDRSSessionHandle Handle() const { return m_handle; }
private:
    NvDRSSessionHandle m_handle{};
};

std::wstring OwnProfileName(const std::wstring& exe) { return L"SpikeBuster " + exe; }

std::wstring ProfileName(NvDRSSessionHandle session, NvDRSProfileHandle profile) {
    NVDRS_PROFILE info{};
    info.version = NVDRS_PROFILE_VER;
    if (NvAPI_DRS_GetProfileInfo(session, profile, &info) != NVAPI_OK) return {};
    return FromNv(info.profileName);
}

// Finds the profile the driver uses for `exe`, creating SpikeBuster's own when there is none.
NvAPI_Status FindOrCreateProfile(NvDRSSessionHandle session, const std::wstring& exe, bool create,
    NvDRSProfileHandle& profile, bool& created) {
    created = false;
    NvAPI_UnicodeString appName{};
    ToNv(appName, exe);
    NVDRS_APPLICATION app{};
    app.version = NVDRS_APPLICATION_VER;
    NvAPI_Status status = NvAPI_DRS_FindApplicationByName(session, appName, &profile, &app);
    if (status != NVAPI_EXECUTABLE_NOT_FOUND || !create) return status;
    NvAPI_UnicodeString name{};
    ToNv(name, OwnProfileName(exe));
    status = NvAPI_DRS_FindProfileByName(session, name, &profile);
    if (status == NVAPI_PROFILE_NOT_FOUND) {
        NVDRS_PROFILE info{};
        info.version = NVDRS_PROFILE_VER;
        ToNv(info.profileName, OwnProfileName(exe));
        status = NvAPI_DRS_CreateProfile(session, &info, &profile);
        if (status != NVAPI_OK) return status;
        created = true;
    } else if (status != NVAPI_OK) {
        return status;
    }
    NVDRS_APPLICATION newApp{};
    newApp.version = NVDRS_APPLICATION_VER;
    ToNv(newApp.appName, exe);
    ToNv(newApp.userFriendlyName, exe);
    status = NvAPI_DRS_CreateApplication(session, profile, &newApp);
    return status;
}

bool RestoreLocked(NvDRSSessionHandle session, const std::wstring& exe, const core::DriverBackupEntry& entry, std::wstring& message);

DrsResult ApplyNow(const std::wstring& exe, int fps) {
    DrsResult r;
    r.kind = DrsResult::Kind::Apply;
    r.exe = exe;
    r.requestedFps = fps;
    std::lock_guard nv(g_nvMutex);
    if (!EnsureNvapi(r.message)) return r;
    Session session;
    NvAPI_Status status = session.Open();
    if (status != NVAPI_OK) { r.message = L"Could not open the NVIDIA driver settings: " + StatusText(status); return r; }
    NvDRSProfileHandle profile{};
    bool created = false;
    status = FindOrCreateProfile(session.Handle(), exe, true, profile, created);
    if (status != NVAPI_OK) { r.message = L"Could not find or create the driver profile for " + exe + L": " + StatusText(status); return r; }
    r.profileName = ProfileName(session.Handle(), profile);

    // Record the original state before the first change, and keep it until restore.
    auto backup = LoadBackup();
    if (backup.Outdated(exe, r.profileName)) {
        // Undo what is left of Flatline's own profile, then note the profile the game uses now.
        std::wstring message;
        if (!RestoreLocked(session.Handle(), exe, backup.Get(exe), message)) { r.message = L"Could not remove Flatline's earlier driver profile: " + message; return r; }
        status = NvAPI_DRS_SaveSettings(session.Handle());   // Before its note goes, or a failure below would leave it behind.
        if (status != NVAPI_OK) { r.message = L"The driver did not save the removal of Flatline's earlier profile: " + StatusText(status); return r; }
        backup.Remove(exe);
        status = FindOrCreateProfile(session.Handle(), exe, true, profile, created);   // The handle may have moved.
        if (status != NVAPI_OK) { r.message = L"Could not find the driver profile for " + exe + L": " + StatusText(status); return r; }
    }
    if (!backup.Has(exe)) {
        core::DriverBackupEntry entry;
        entry.profileName = r.profileName;
        entry.createdProfile = created;
        NVDRS_SETTING current{};
        current.version = NVDRS_SETTING_VER;
        if (!created && NvAPI_DRS_GetSetting(session.Handle(), profile, FRL_FPS_ID, &current) == NVAPI_OK &&
            current.settingLocation == NVDRS_CURRENT_PROFILE_LOCATION) {
            entry.hadValue = true;
            entry.value = current.u32CurrentValue;
            entry.predefined = current.isCurrentPredefined != 0;
        }
        backup.Set(exe, entry);
        if (!SaveBackup(backup)) { r.message = L"Could not write the driver backup file, so the driver was not changed."; return r; }
    }

    NVDRS_SETTING setting{};
    setting.version = NVDRS_SETTING_VER;
    setting.settingId = FRL_FPS_ID;
    setting.settingType = NVDRS_DWORD_TYPE;
    setting.u32CurrentValue = static_cast<NvU32>(std::clamp(fps, 1, static_cast<int>(FRL_FPS_MAX)));
    status = NvAPI_DRS_SetSetting(session.Handle(), profile, &setting);
    if (status == NVAPI_OK) status = NvAPI_DRS_SaveSettings(session.Handle());
    if (status != NVAPI_OK) { r.message = L"The driver refused the frame-rate cap: " + StatusText(status); return r; }
    r.ok = true;
    r.fps = static_cast<int>(setting.u32CurrentValue);
    r.message = L"Driver cap set to " + std::to_wstring(r.fps) + L" fps in profile “" + r.profileName + L"”.";
    return r;
}

// Call with g_nvMutex held and NVAPI initialized.
bool RestoreLocked(NvDRSSessionHandle session, const std::wstring& exe, const core::DriverBackupEntry& entry, std::wstring& message) {
    NvAPI_UnicodeString name{};
    ToNv(name, entry.profileName);
    NvDRSProfileHandle profile{};
    NvAPI_Status status = NvAPI_DRS_FindProfileByName(session, name, &profile);
    if (status == NVAPI_PROFILE_NOT_FOUND && entry.createdProfile) {
        // SpikeBuster's own profile is already gone. Never fall back to another profile here:
        // restoring a created profile deletes it, and that must not hit NVIDIA's game profile.
        message = L"Profile already gone.";
        return true;
    }
    if (status == NVAPI_PROFILE_NOT_FOUND) {
        // Renamed or removed meanwhile: fall back to whatever profile now owns the game.
        bool created = false;
        status = FindOrCreateProfile(session, exe, false, profile, created);
        if (status == NVAPI_EXECUTABLE_NOT_FOUND || status == NVAPI_PROFILE_NOT_FOUND) { message = L"Profile already gone."; return true; }
    }
    if (status != NVAPI_OK) { message = StatusText(status); return false; }
    // Flatline's own profile also holds a fixed refresh setting (1.38): keep the profile.
    const bool shared = entry.createdProfile && LoadBackup(FixedBackupPath()).Has(exe);
    if (entry.createdProfile && !shared) {
        status = NvAPI_DRS_DeleteProfile(session, profile);
    } else if (shared) {
        status = NvAPI_DRS_DeleteProfileSetting(session, profile, FRL_FPS_ID);
        if (status == NVAPI_SETTING_NOT_FOUND) status = NVAPI_OK;
    } else if (entry.hadValue && entry.predefined) {
        status = NvAPI_DRS_RestoreProfileDefaultSetting(session, profile, FRL_FPS_ID);
    } else if (entry.hadValue) {
        NVDRS_SETTING setting{};
        setting.version = NVDRS_SETTING_VER;
        setting.settingId = FRL_FPS_ID;
        setting.settingType = NVDRS_DWORD_TYPE;
        setting.u32CurrentValue = entry.value;
        status = NvAPI_DRS_SetSetting(session, profile, &setting);
    } else {
        status = NvAPI_DRS_DeleteProfileSetting(session, profile, FRL_FPS_ID);
        if (status == NVAPI_SETTING_NOT_FOUND) status = NVAPI_OK;
    }
    if (status != NVAPI_OK) { message = StatusText(status); return false; }
    return true;
}

DrsResult RestoreNow(const std::wstring& exe, bool all) {
    DrsResult r;
    r.kind = all ? DrsResult::Kind::RestoreAll : DrsResult::Kind::Restore;
    r.exe = exe;
    std::lock_guard nv(g_nvMutex);
    auto backup = LoadBackup();
    std::vector<std::wstring> games;
    if (all) for (const auto& [game, entry] : backup.All()) games.push_back(game);
    else if (backup.Has(exe)) games.push_back(core::LowerName(exe));
    if (games.empty()) { r.ok = true; r.message = L"Nothing to restore: Flatline has not changed the driver settings."; return r; }
    if (!EnsureNvapi(r.message)) return r;
    Session session;
    NvAPI_Status status = session.Open();
    if (status != NVAPI_OK) { r.message = L"Could not open the NVIDIA driver settings: " + StatusText(status); return r; }
    int restored = 0;
    std::wstring failures;
    for (const auto& game : games) {
        std::wstring message;
        if (RestoreLocked(session.Handle(), game, backup.Get(game), message)) { backup.Remove(game); ++restored; }
        else failures += (failures.empty() ? L"" : L"; ") + game + L": " + message;
    }
    status = NvAPI_DRS_SaveSettings(session.Handle());
    if (status != NVAPI_OK) { r.message = L"The driver did not save the restored settings: " + StatusText(status); return r; }
    SaveBackup(backup);
    r.ok = failures.empty();
    r.fps = restored;
    r.message = failures.empty()
        ? (restored == 1 ? L"Driver settings restored for " + games.front() + L"." : L"Driver settings restored for " + std::to_wstring(restored) + L" games.")
        : L"Some driver settings could not be restored: " + failures;
    return r;
}

// ---------------------------------------------------------------------------
// Fixed refresh for apps (1.38)
// ---------------------------------------------------------------------------

constexpr std::array<NvU32, 2> kFixedSettings{VRR_APP_OVERRIDE_ID, VRR_APP_OVERRIDE_REQUEST_STATE_ID};

std::wstring FixedKey(const std::wstring& exe, size_t setting) { return core::LowerName(exe) + (setting ? kRequestSuffix : L""); }

// Puts one setting back as the backup recorded it. Call with g_nvMutex held.
NvAPI_Status RestoreSetting(NvDRSSessionHandle session, NvDRSProfileHandle profile, NvU32 id, const core::DriverBackupEntry& entry) {
    NvAPI_Status status;
    if (entry.hadValue && entry.predefined) {
        status = NvAPI_DRS_RestoreProfileDefaultSetting(session, profile, id);
    } else if (entry.hadValue) {
        NVDRS_SETTING setting{};
        setting.version = NVDRS_SETTING_VER;
        setting.settingId = id;
        setting.settingType = NVDRS_DWORD_TYPE;
        setting.u32CurrentValue = entry.value;
        status = NvAPI_DRS_SetSetting(session, profile, &setting);
    } else {
        status = NvAPI_DRS_DeleteProfileSetting(session, profile, id);
    }
    return status == NVAPI_SETTING_NOT_FOUND ? NVAPI_OK : status;
}

// Undoes fixed refresh for one app and drops it from `backup`. Call with g_nvMutex held.
bool FixedOffLocked(NvDRSSessionHandle session, core::DriverBackup& backup, const std::wstring& exe, std::wstring& message) {
    const auto entry = backup.Get(FixedKey(exe, 0));
    NvAPI_UnicodeString name{};
    ToNv(name, entry.profileName);
    NvDRSProfileHandle profile{};
    NvAPI_Status status = NvAPI_DRS_FindProfileByName(session, name, &profile);
    if (status == NVAPI_PROFILE_NOT_FOUND && !entry.createdProfile) {
        bool created = false;
        status = FindOrCreateProfile(session, exe, false, profile, created);
    }
    if (status == NVAPI_PROFILE_NOT_FOUND || status == NVAPI_EXECUTABLE_NOT_FOUND) {   // Already gone.
        status = NVAPI_OK;
        profile = nullptr;
    }
    if (status != NVAPI_OK) { message = StatusText(status); return false; }
    if (profile) {
        // Flatline's own profile goes unless it also holds a cap for this exe.
        if (entry.createdProfile && !LoadBackup().Has(exe)) {
            status = NvAPI_DRS_DeleteProfile(session, profile);
        } else {
            for (size_t i = 0; i < kFixedSettings.size() && status == NVAPI_OK; ++i)
                status = RestoreSetting(session, profile, kFixedSettings[i], backup.Get(FixedKey(exe, i)));
        }
        if (status != NVAPI_OK) { message = StatusText(status); return false; }
    }
    backup.Remove(FixedKey(exe, 0));
    backup.Remove(FixedKey(exe, 1));
    return true;
}

DrsResult FixedRefreshNow(const std::wstring& exe, bool on, bool all) {
    DrsResult r;
    r.kind = all ? DrsResult::Kind::FixedRefreshAll : DrsResult::Kind::FixedRefresh;
    r.exe = exe;
    r.requestedFps = on ? 1 : 0;
    std::lock_guard nv(g_nvMutex);
    auto backup = LoadBackup(FixedBackupPath());
    std::vector<std::wstring> apps;
    if (all) {
        for (const auto& [key, entry] : backup.All())
            if (key.size() < wcslen(kRequestSuffix) || key.compare(key.size() - wcslen(kRequestSuffix), std::wstring::npos, kRequestSuffix) != 0) apps.push_back(key);
    } else if (!on && backup.Has(FixedKey(exe, 0))) {
        apps.push_back(core::LowerName(exe));
    }
    if (!on && apps.empty()) { r.ok = true; return r; }
    if (on && backup.Has(FixedKey(exe, 0))) { r.ok = true; return r; }   // Already set.
    if (!EnsureNvapi(r.message)) return r;
    Session session;
    NvAPI_Status status = session.Open();
    if (status != NVAPI_OK) { r.message = L"Could not open the NVIDIA driver settings: " + StatusText(status); return r; }
    if (!on) {
        std::wstring failures;
        int done = 0;
        for (const auto& app : apps) {
            std::wstring message;
            if (FixedOffLocked(session.Handle(), backup, app, message)) ++done;
            else failures += (failures.empty() ? L"" : L"; ") + app + L": " + message;
        }
        status = NvAPI_DRS_SaveSettings(session.Handle());
        if (status != NVAPI_OK) { r.message = L"The driver did not save the change: " + StatusText(status); return r; }
        SaveBackup(backup, FixedBackupPath());
        r.ok = failures.empty();
        r.fps = done;
        if (!r.ok) r.message = L"Could not undo fixed refresh for " + failures;
        return r;
    }
    NvDRSProfileHandle profile{};
    bool created = false;
    status = FindOrCreateProfile(session.Handle(), exe, true, profile, created);
    if (status != NVAPI_OK) { r.message = L"Could not find or create the driver profile for " + exe + L": " + StatusText(status); return r; }
    r.profileName = ProfileName(session.Handle(), profile);
    for (size_t i = 0; i < kFixedSettings.size(); ++i) {
        core::DriverBackupEntry entry;
        entry.profileName = r.profileName;
        entry.createdProfile = created;
        NVDRS_SETTING current{};
        current.version = NVDRS_SETTING_VER;
        if (!created && NvAPI_DRS_GetSetting(session.Handle(), profile, kFixedSettings[i], &current) == NVAPI_OK &&
            current.settingLocation == NVDRS_CURRENT_PROFILE_LOCATION) {
            entry.hadValue = true;
            entry.value = current.u32CurrentValue;
            entry.predefined = current.isCurrentPredefined != 0;
        }
        backup.Set(FixedKey(exe, i), entry);
    }
    if (!SaveBackup(backup, FixedBackupPath())) { r.message = L"Could not write the driver backup file, so the driver was not changed."; return r; }
    for (size_t i = 0; i < kFixedSettings.size() && status == NVAPI_OK; ++i) {
        NVDRS_SETTING setting{};
        setting.version = NVDRS_SETTING_VER;
        setting.settingId = kFixedSettings[i];
        setting.settingType = NVDRS_DWORD_TYPE;
        setting.u32CurrentValue = i == 0 ? VRR_APP_OVERRIDE_FIXED_REFRESH : VRR_APP_OVERRIDE_REQUEST_STATE_FIXED_REFRESH;
        status = NvAPI_DRS_SetSetting(session.Handle(), profile, &setting);
    }
    if (status == NVAPI_OK) status = NvAPI_DRS_SaveSettings(session.Handle());
    if (status != NVAPI_OK) {
        // Nothing half-done: put back what was written and forget the app.
        std::wstring ignored;
        FixedOffLocked(session.Handle(), backup, exe, ignored);
        NvAPI_DRS_SaveSettings(session.Handle());
        SaveBackup(backup, FixedBackupPath());
        r.message = L"The driver refused fixed refresh for " + exe + L": " + StatusText(status);
        return r;
    }
    r.ok = true;
    return r;
}

// ---------------------------------------------------------------------------
// Vulkan/OpenGL present method (1.53)
// ---------------------------------------------------------------------------

std::filesystem::path PresentBackupPath() { return g_backupPath.parent_path() / L"present-method-backup.ini"; }
constexpr const wchar_t* kPresentKey = L"global";

// The value in the current global profile; Auto (the driver default) when none is set. Call with g_nvMutex held.
int ReadPresentMethod(NvDRSSessionHandle session, NvDRSProfileHandle profile) {
    NVDRS_SETTING current{};
    current.version = NVDRS_SETTING_VER;
    const NvAPI_Status status = NvAPI_DRS_GetSetting(session, profile, OGL_CPL_PREFER_DXPRESENT_ID, &current);
    if (status == NVAPI_SETTING_NOT_FOUND) return OGL_CPL_PREFER_DXPRESENT_AUTO;
    if (status != NVAPI_OK) return -1;
    return static_cast<int>(current.u32CurrentValue);
}

// action: 0 read, 1 set Prefer layered, 2 put the old state back.
DrsResult PresentMethodNow(int action) {
    DrsResult r;
    r.kind = DrsResult::Kind::PresentMethod;
    r.requestedFps = action;
    std::lock_guard nv(g_nvMutex);
    auto backup = LoadBackup(PresentBackupPath());
    const bool hadBackup = backup.Has(kPresentKey);
    if (action == 2 && !hadBackup) action = 0;   // Nothing of Flatline's to undo.
    if (!EnsureNvapi(r.message)) return r;
    Session session;
    NvAPI_Status status = session.Open();
    if (status != NVAPI_OK) { r.message = L"Could not open the NVIDIA driver settings: " + StatusText(status); return r; }
    NvDRSProfileHandle profile{};
    status = NvAPI_DRS_GetCurrentGlobalProfile(session.Handle(), &profile);
    if (status != NVAPI_OK) { r.message = L"Could not read the NVIDIA global settings: " + StatusText(status); return r; }
    if (action == 1 && !backup.Has(kPresentKey)) {
        core::DriverBackupEntry entry;
        entry.profileName = ProfileName(session.Handle(), profile);
        NVDRS_SETTING current{};
        current.version = NVDRS_SETTING_VER;
        if (NvAPI_DRS_GetSetting(session.Handle(), profile, OGL_CPL_PREFER_DXPRESENT_ID, &current) == NVAPI_OK &&
            current.settingLocation == NVDRS_CURRENT_PROFILE_LOCATION) {
            entry.hadValue = true;
            entry.value = current.u32CurrentValue;
            entry.predefined = current.isCurrentPredefined != 0;
        }
        backup.Set(kPresentKey, entry);
        if (!SaveBackup(backup, PresentBackupPath())) { r.message = L"Could not write the driver backup file, so the driver was not changed."; return r; }
    }
    if (action == 1) {
        NVDRS_SETTING setting{};
        setting.version = NVDRS_SETTING_VER;
        setting.settingId = OGL_CPL_PREFER_DXPRESENT_ID;
        setting.settingType = NVDRS_DWORD_TYPE;
        setting.u32CurrentValue = OGL_CPL_PREFER_DXPRESENT_PREFER_ENABLED;
        status = NvAPI_DRS_SetSetting(session.Handle(), profile, &setting);
        if (status == NVAPI_OK) status = NvAPI_DRS_SaveSettings(session.Handle());
        if (status != NVAPI_OK) {
            // Nothing half-done: put back what was there and forget the change.
            if (!hadBackup) {
                RestoreSetting(session.Handle(), profile, OGL_CPL_PREFER_DXPRESENT_ID, backup.Get(kPresentKey));
                NvAPI_DRS_SaveSettings(session.Handle());
                backup.Remove(kPresentKey);
                SaveBackup(backup, PresentBackupPath());
            }
            r.message = L"The driver refused the change: " + StatusText(status);
            r.presentMethod = ReadPresentMethod(session.Handle(), profile);
            return r;
        }
    } else if (action == 2) {
        const auto entry = backup.Get(kPresentKey);
        // The profile that was changed, if the global profile was switched since.
        NvAPI_UnicodeString name{};
        ToNv(name, entry.profileName);
        NvDRSProfileHandle changed{};
        if (entry.profileName.empty() || NvAPI_DRS_FindProfileByName(session.Handle(), name, &changed) != NVAPI_OK) changed = profile;
        status = RestoreSetting(session.Handle(), changed, OGL_CPL_PREFER_DXPRESENT_ID, entry);
        if (status == NVAPI_OK) status = NvAPI_DRS_SaveSettings(session.Handle());
        if (status != NVAPI_OK) { r.message = L"Could not put the Vulkan/OpenGL present method back: " + StatusText(status); r.presentMethod = ReadPresentMethod(session.Handle(), profile); return r; }
        backup.Remove(kPresentKey);
        if (!SaveBackup(backup, PresentBackupPath())) { r.message = L"The setting is back, but the backup file could not be removed."; }
    }
    r.presentMethod = ReadPresentMethod(session.Handle(), profile);
    r.ok = r.presentMethod >= 0 && r.message.empty();
    if (r.presentMethod < 0 && r.message.empty()) r.message = L"Could not read the Vulkan/OpenGL present method.";
    return r;
}

DrsResult ReadNow(const std::wstring& exe, const std::wstring& path) {
    DrsResult r;
    r.kind = DrsResult::Kind::Read;
    r.exe = exe;
    std::lock_guard nv(g_nvMutex);
    if (!EnsureNvapi(r.message)) return r;
    Session session;
    NvAPI_Status status = session.Open();
    if (status != NVAPI_OK) { r.message = StatusText(status); return r; }
    NvDRSProfileHandle profile{};
    bool created = false;
    status = FindOrCreateProfile(session.Handle(), exe, false, profile, created);
    r.ok = true;
    // The driver matches a game by its full path, and a bare name can find another profile or none
    // (NvAPI_DRS_FindApplicationByName). The cap keeps the profile its undo note names.
    NvDRSProfileHandle gameProfile{};
    if (!path.empty()) {
        std::wstring slashes = path;
        std::replace(slashes.begin(), slashes.end(), L'\\', L'/');
        NvDRSProfileHandle byPath{};
        bool ignored = false;
        if (FindOrCreateProfile(session.Handle(), slashes, false, byPath, ignored) == NVAPI_OK) gameProfile = byPath;
    }
    if (!gameProfile && status == NVAPI_OK) gameProfile = profile;
    if (gameProfile) r.dlssProfile = ProfileName(session.Handle(), gameProfile);
    // The NVIDIA app's DLSS override (also DLSSX): the game's profile first, then the global one.
    constexpr NvU32 kSrPresetId = 0x10E41DF3;   // NGX_DLSS_SR_OVERRIDE_RENDER_PRESET_SELECTION_ID
    constexpr NvU32 kRrPresetId = 0x10E41DF7;   // NGX_DLSS_RR_OVERRIDE_RENDER_PRESET_SELECTION_ID
    constexpr NvU32 kSrDriverId = 0x10E41E01;   // 1: Super Resolution uses the driver's newest DLSS.
    constexpr NvU32 kRrDriverId = 0x10E41E02;   // 1: Ray Reconstruction likewise.
    constexpr NvU32 kFgDriverId = 0x10E41E03;   // 1: Frame Generation likewise.
    NvDRSProfileHandle global{}, base{};
    const bool hasGlobal = NvAPI_DRS_GetCurrentGlobalProfile(session.Handle(), &global) == NVAPI_OK;
    const bool hasBase = NvAPI_DRS_GetBaseProfile(session.Handle(), &base) == NVAPI_OK;
    // The game's own value when its profile sets `id` (0 included, so the game can turn
    // a global override off), else the first nonzero value up the chain; -1 when none.
    auto readSetting = [&](NvU32 id) {
        auto one = [&](NvDRSProfileHandle p) -> int {
            NVDRS_SETTING value{};
            value.version = NVDRS_SETTING_VER;
            if (NvAPI_DRS_GetSetting(session.Handle(), p, id, &value) == NVAPI_OK && value.settingType == NVDRS_DWORD_TYPE &&
                (value.u32CurrentValue != 0 || value.settingLocation == NVDRS_CURRENT_PROFILE_LOCATION))
                return static_cast<int>(value.u32CurrentValue);
            return -1;
        };
        int v = gameProfile ? one(gameProfile) : -1;
        if (v < 0 && hasGlobal) v = one(global);
        if (v < 0 && hasBase) v = one(base);
        return v;
    };
    r.dlssPresetOverride = readSetting(kSrPresetId);
    r.dlssRrPresetOverride = readSetting(kRrPresetId);
    constexpr NvU32 kFgPresetId = 0x10E41DF1;   // NGX_DLSS_FG_OVERRIDE_RENDER_PRESET_SELECTION_ID
    r.dlssFgPresetOverride = readSetting(kFgPresetId);
    if (readSetting(kSrDriverId) == 1) r.dlssDriverMask |= core::kDriverDlssSr;
    if (readSetting(kRrDriverId) == 1) r.dlssDriverMask |= core::kDriverDlssRr;
    if (readSetting(kFgDriverId) == 1) r.dlssDriverMask |= core::kDriverDlssFg;
    // RTX HDR (1.41): the NVIDIA app's per-game switch, or its global one.
    constexpr NvU32 kRtxHdrId = 0x00DD48FB;   // 1: RTX HDR on.
    r.rtxHdr = readSetting(kRtxHdrId) == 1 ? 1 : 0;
    // 1.68: whether a present waits for the refresh (motion clarity's check report).
    // The game's profile when it sets the value, else the global profile, else the
    // base profile, else the driver's default; `from` says which (core::DriverSettingFrom).
    auto effective = [&](NvU32 id, long long fallback, int& from) -> long long {
        const NvDRSProfileHandle chain[3]{status == NVAPI_OK ? profile : nullptr, hasGlobal ? global : nullptr, hasBase ? base : nullptr};
        for (int i = 0; i < 3; ++i) {
            if (!chain[i]) continue;
            NVDRS_SETTING value{};
            value.version = NVDRS_SETTING_VER;
            if (NvAPI_DRS_GetSetting(session.Handle(), chain[i], id, &value) != NVAPI_OK || value.settingType != NVDRS_DWORD_TYPE) continue;
            if (value.settingLocation != NVDRS_CURRENT_PROFILE_LOCATION) {
                // Inherited: the location says from where.
                from = value.settingLocation == NVDRS_GLOBAL_PROFILE_LOCATION ? static_cast<int>(core::DriverSettingFrom::Global)
                     : value.settingLocation == NVDRS_BASE_PROFILE_LOCATION ? static_cast<int>(core::DriverSettingFrom::Base)
                     : static_cast<int>(core::DriverSettingFrom::DriverDefault);
            } else if (i == 0) {
                from = static_cast<int>(value.isCurrentPredefined ? core::DriverSettingFrom::NvidiaProfile : core::DriverSettingFrom::GameProfile);
            } else {
                from = static_cast<int>(i == 1 ? core::DriverSettingFrom::Global : core::DriverSettingFrom::Base);
            }
            return static_cast<long long>(value.u32CurrentValue);
        }
        from = static_cast<int>(core::DriverSettingFrom::DriverDefault);
        return fallback;
    };
    static_assert(core::kNvVsyncApp == VSYNCMODE_PASSIVE && core::kNvVsyncOff == VSYNCMODE_FORCEOFF && core::kNvVsyncOn == VSYNCMODE_FORCEON &&
                  core::kNvVsyncFast == VSYNCMODE_VIRTUAL && core::kNvVsyncHalf == VSYNCMODE_FLIPINTERVAL2 &&
                  core::kNvVsyncThird == VSYNCMODE_FLIPINTERVAL3 && core::kNvVsyncQuarter == VSYNCMODE_FLIPINTERVAL4, "core::kNvVsync* must match NVAPI");
    r.vsync = effective(VSYNCMODE_ID, VSYNCMODE_DEFAULT, r.vsyncFrom);
    r.gsyncApp = effective(VRR_APP_OVERRIDE_ID, VRR_APP_OVERRIDE_DEFAULT, r.gsyncAppFrom);
    r.gsyncGlobal = effective(VRR_MODE_ID, VRR_MODE_DEFAULT, r.gsyncGlobalFrom);
    if (status != NVAPI_OK) return r;   // No profile: no cap.
    r.profileName = ProfileName(session.Handle(), profile);
    NVDRS_SETTING setting{};
    setting.version = NVDRS_SETTING_VER;
    if (NvAPI_DRS_GetSetting(session.Handle(), profile, FRL_FPS_ID, &setting) == NVAPI_OK) r.fps = static_cast<int>(setting.u32CurrentValue);
    return r;
}

DrsResult NgxStateNow(DWORD pid) {
    DrsResult r;
    r.kind = DrsResult::Kind::NgxState;
    r.pid = pid;
    std::lock_guard nv(g_nvMutex);
    if (!EnsureNvapi(r.message)) return r;
    NV_NGX_DLSS_OVERRIDE_GET_STATE_PARAMS state{};
    state.version = NV_NGX_DLSS_OVERRIDE_GET_STATE_PARAMS_VER;
    state.processIdentifier = pid;
    NvAPI_Status status = NvAPI_NGX_GetNGXOverrideState(&state);
    if (status == NVAPI_INCOMPATIBLE_STRUCT_VERSION) {
        // Drivers before the V2 structure.
        NV_NGX_DLSS_OVERRIDE_GET_STATE_PARAMS_V1 v1{};
        v1.version = NV_NGX_DLSS_OVERRIDE_GET_STATE_PARAMS_VER1;
        v1.processIdentifier = pid;
        status = NvAPI_NGX_GetNGXOverrideState(reinterpret_cast<NV_NGX_DLSS_OVERRIDE_GET_STATE_PARAMS*>(&v1));
        if (status == NVAPI_OK) {
            state.feedbackMaskSR = v1.feedbackMaskSR; state.feedbackMaskRR = v1.feedbackMaskRR; state.feedbackMaskFG = v1.feedbackMaskFG;
            state.renderPreset = v1.renderPreset; state.frameGenerationPreset = v1.frameGenerationPreset;
        }
    }
    if (status != NVAPI_OK) { r.message = StatusText(status); return r; }
    r.ok = r.ngxRead = true;
    constexpr NvU64 kLoaded = NV_NGX_DLSS_OVERRIDE_FLAG_ENABLED | NV_NGX_DLSS_OVERRIDE_FLAG_DLL_LOADED;
    constexpr NvU64 kFailed = NV_NGX_DLSS_OVERRIDE_FLAG_ERR_FAILED | NV_NGX_DLSS_OVERRIDE_FLAG_ERR_DENIED |
        NV_NGX_DLSS_OVERRIDE_FLAG_ERR_NOT_FOUND | NV_NGX_DLSS_OVERRIDE_FLAG_ERR_DLL_LOAD;
    auto part = [&](NvU64 mask, int bit, NvU32 preset, int& out) {
        if ((mask & kLoaded) == kLoaded && !(mask & kFailed)) r.ngxDriverMask |= bit;
        if (mask & NV_NGX_DLSS_OVERRIDE_FLAG_CREATED) r.ngxCreatedMask |= bit;
        if ((mask & NV_NGX_DLSS_OVERRIDE_FLAG_PRESET) && preset > 0 && preset <= 0xFFFFFF) out = static_cast<int>(preset);
    };
    part(state.feedbackMaskSR, core::kDriverDlssSr, state.renderPreset, r.ngxSrPreset);
    part(state.feedbackMaskRR, core::kDriverDlssRr, state.renderPreset, r.ngxRrPreset);
    part(state.feedbackMaskFG, core::kDriverDlssFg, state.frameGenerationPreset, r.ngxFgPreset);
    return r;
}

void WorkerLoop() {
    {
        std::lock_guard nv(g_nvMutex);
        std::wstring error;
        EnsureNvapi(error);
    }
    if (g_window) PostMessageW(g_window, g_message, 0, 0);
    for (;;) {
        Request request;
        {
            std::unique_lock lock(g_mutex);
            g_wake.wait(lock, [] { return g_stop || !g_queue.empty(); });
            if (g_stop) return;
            request = g_queue.front();
            g_queue.pop_front();
        }
        DrsResult result;
        switch (request.kind) {
        case DrsResult::Kind::Apply: result = ApplyNow(request.exe, request.fps); break;
        case DrsResult::Kind::Restore: result = RestoreNow(request.exe, false); break;
        case DrsResult::Kind::RestoreAll: result = RestoreNow(L"", true); break;
        case DrsResult::Kind::Read: result = ReadNow(request.exe, request.path); break;
        case DrsResult::Kind::NgxState: result = NgxStateNow(static_cast<DWORD>(request.fps)); break;
        case DrsResult::Kind::FixedRefresh: result = FixedRefreshNow(request.exe, request.fps != 0, false); break;
        case DrsResult::Kind::FixedRefreshAll: result = FixedRefreshNow(L"", false, true); break;
        case DrsResult::Kind::PresentMethod: result = PresentMethodNow(request.fps); break;
        }
        {
            std::lock_guard lock(g_mutex);
            g_results.push_back(std::move(result));
        }
        if (g_window) PostMessageW(g_window, g_message, 0, 0);
    }
}

void Enqueue(Request request) {
    {
        std::lock_guard lock(g_mutex);
        if (request.kind == DrsResult::Kind::NgxState) {
            for (const auto& pending : g_queue) if (pending.kind == request.kind && pending.fps == request.fps) return;
        }
        if (request.kind == DrsResult::Kind::Apply || request.kind == DrsResult::Kind::Read) {
            for (auto& pending : g_queue) {
                if (pending.kind == request.kind && core::LowerName(pending.exe) == core::LowerName(request.exe)) { pending.fps = request.fps; pending.path = request.path; return; }
            }
        }
        g_queue.push_back(std::move(request));
    }
    g_wake.notify_one();
}

} // namespace

void StartDrsWorker(HWND window, UINT message, std::filesystem::path backupFile) {
    if (g_thread.joinable()) return;
    g_window = window;
    g_message = message;
    g_backupPath = std::move(backupFile);
    g_stop = false;
    g_thread = std::thread(WorkerLoop);
}

void StopDrsWorker() {
    {
        std::lock_guard lock(g_mutex);
        g_stop = true;
        g_queue.clear();
    }
    g_wake.notify_all();
    if (g_thread.joinable()) g_thread.join();
    g_window = nullptr;
}

DriverInfo Driver() {
    std::lock_guard lock(g_mutex);
    return g_driver;
}

void RequestApply(const std::wstring& exe, int fps) { Enqueue({DrsResult::Kind::Apply, exe, fps}); }
void RequestRestore(const std::wstring& exe) { Enqueue({DrsResult::Kind::Restore, exe, 0}); }
void RequestRestoreAll() { Enqueue({DrsResult::Kind::RestoreAll, L"", 0}); }
void RequestRead(const std::wstring& exe, const std::wstring& path) { Enqueue({DrsResult::Kind::Read, exe, 0, path}); }
void RequestNgxState(DWORD pid) { if (pid) Enqueue({DrsResult::Kind::NgxState, L"", static_cast<int>(pid)}); }
void RequestFixedRefresh(const std::wstring& exe, bool on) { Enqueue({DrsResult::Kind::FixedRefresh, exe, on ? 1 : 0}); }
void RequestFixedRefreshOffAll() { Enqueue({DrsResult::Kind::FixedRefreshAll, L"", 0}); }
void RequestPresentMethodRead() { Enqueue({DrsResult::Kind::PresentMethod, L"", 0}); }
void RequestPresentMethod(bool layered) { Enqueue({DrsResult::Kind::PresentMethod, L"", layered ? 1 : 2}); }

bool PresentMethodChanged() { return LoadBackup(PresentBackupPath()).Has(kPresentKey); }

bool RestorePresentMethodNow(std::wstring& error) {
    if (!PresentMethodChanged()) return true;
    const auto result = PresentMethodNow(2);
    if (!result.ok) error = result.message;
    return result.ok;
}

std::vector<std::wstring> FixedRefreshApps() {
    std::vector<std::wstring> apps;
    const size_t suffix = wcslen(kRequestSuffix);
    const auto backup = LoadBackup(FixedBackupPath());
    for (const auto& [key, entry] : backup.All())
        if (key.size() < suffix || key.compare(key.size() - suffix, std::wstring::npos, kRequestSuffix) != 0) apps.push_back(key);
    return apps;
}

bool RestoreFixedRefreshNow(const std::vector<std::wstring>& exes, std::wstring& error) {
    bool ok = true;
    for (const auto& exe : exes) {
        const auto result = FixedRefreshNow(exe, false, false);
        if (!result.ok) { ok = false; error = result.message; }
    }
    return ok;
}

int RestoreFixedRefreshNow(std::wstring& error) {
    if (FixedRefreshApps().empty()) return 0;
    const auto result = FixedRefreshNow(L"", false, true);
    if (!result.ok) error = result.message;
    return result.fps;
}

std::vector<DrsResult> TakeResults() {
    std::lock_guard lock(g_mutex);
    std::vector<DrsResult> out;
    out.swap(g_results);
    return out;
}

void SetBackupFile(std::filesystem::path backupFile) { g_backupPath = std::move(backupFile); }

int RestoreAllNow(std::wstring& error) {
    const auto result = RestoreNow(L"", true);
    if (!result.ok) error = result.message;
    return result.fps;
}

std::vector<std::wstring> BackedUpGames() {
    // Read without the NVAPI lock so the UI never waits on a driver call; the file is replaced atomically.
    std::vector<std::wstring> games;
    const auto backup = LoadBackup();
    for (const auto& [game, entry] : backup.All()) games.push_back(game);
    return games;
}

} // namespace spikebuster::nvidia
