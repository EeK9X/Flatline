#include "overlay_block.h"

#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

namespace spikebuster::overlayblock {
namespace {

std::wstring Lower(std::wstring text) {
    for (auto& c : text) c = static_cast<wchar_t>(towlower(c));
    return text;
}

std::filesystem::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw)) && raw) path = raw;
    CoTaskMemFree(raw);
    return path;
}

std::filesystem::path SteamFolder() {
    wchar_t value[MAX_PATH]{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS && value[0]) {
        std::wstring path = value;
        std::replace(path.begin(), path.end(), L'/', L'\\');
        return path;
    }
    size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS && value[0])
        return value;
    return {};
}

std::filesystem::path Base(int base) {
    switch (base) {
    case 0: return KnownFolder(FOLDERID_ProgramFiles);
    case 1: return KnownFolder(FOLDERID_ProgramFilesX86);
    case 2: return KnownFolder(FOLDERID_LocalAppData);
    case 3: return KnownFolder(FOLDERID_ProgramData);
    case 4: return SteamFolder();
    default: return {};
    }
}

bool IsReparsePoint(const std::filesystem::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

void Search(const std::filesystem::path& folder, int depth, std::vector<OverlayFile>& found, int& budget) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        if (--budget < 0) return;   // A folder far bigger than any overlay's: stop looking.
        const auto& entry = *it;
        std::error_code typeError;
        if (entry.is_directory(typeError)) {
            if (depth > 0 && !IsReparsePoint(entry.path())) Search(entry.path(), depth - 1, found, budget);
            continue;
        }
        if (const auto id = core::BlockableFromPath(Lower(entry.path().wstring())))
            found.push_back({entry.path(), *id, IsBlocked(entry.path())});
    }
}

struct SecurityDescriptor {
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL dacl = nullptr;
    ~SecurityDescriptor() { if (sd) LocalFree(sd); }
};

bool ReadDacl(const std::filesystem::path& file, SecurityDescriptor& out, std::wstring& error) {
    const DWORD result = GetNamedSecurityInfoW(file.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &out.dacl, nullptr, &out.sd);
    if (result != ERROR_SUCCESS) { error = L"Couldn't read the permissions of " + file.filename().wstring() + L" (error " + std::to_wstring(result) + L")."; return false; }
    return true;
}

bool IsOurs(const void* ace) {
    const auto* header = static_cast<const ACE_HEADER*>(ace);
    if (header->AceType != ACCESS_DENIED_ACE_TYPE) return false;
    const auto* denied = static_cast<const ACCESS_DENIED_ACE*>(ace);
    PWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(const_cast<DWORD*>(&denied->SidStart), &sid)) return false;
    const bool ours = core::IsFlatlineBlockEntry(header->AceType, denied->Mask, header->AceFlags, sid);
    LocalFree(sid);
    return ours;
}

bool HasOurEntry(PACL dacl) {
    if (!dacl) return false;
    for (DWORD i = 0; i < dacl->AceCount; ++i) {
        void* ace = nullptr;
        if (GetAce(dacl, i, &ace) && IsOurs(ace)) return true;
    }
    return false;
}

// Writes the DACL back with its protection as it was, so inherited entries stay inherited.
DWORD WriteDacl(const std::filesystem::path& file, PSECURITY_DESCRIPTOR sd, PACL dacl) {
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    GetSecurityDescriptorControl(sd, &control, &revision);
    const SECURITY_INFORMATION info = DACL_SECURITY_INFORMATION |
        ((control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
    std::wstring path = file.wstring();
    return SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, info, nullptr, nullptr, dacl, nullptr);
}

std::mutex g_watchLock;
HANDLE g_watchStop = nullptr;
std::thread g_watchThread;

} // namespace

std::vector<SearchFolder> SearchFolders() {
    std::vector<SearchFolder> folders;
    for (const auto& root : core::OverlaySearchRoots()) {
        auto base = Base(root.base);
        if (base.empty()) continue;
        auto path = root.folder[0] ? base / root.folder : base;
        std::error_code ec;
        if (!std::filesystem::is_directory(path, ec)) continue;
        const auto lower = Lower(path.wstring());
        if (std::any_of(folders.begin(), folders.end(), [&](const SearchFolder& f) { return Lower(f.path.wstring()) == lower; })) continue;
        folders.push_back({path, root.depth});
    }
    return folders;
}

std::vector<OverlayFile> FindOverlayFiles() {
    std::vector<OverlayFile> found;
    for (const auto& folder : SearchFolders()) {
        int budget = 20000;
        Search(folder.path, folder.depth, found, budget);
    }
    return found;
}

bool IsBlocked(const std::filesystem::path& file) {
    SecurityDescriptor sd;
    std::wstring error;
    return ReadDacl(file, sd, error) && HasOurEntry(sd.dacl);
}

bool Block(const std::filesystem::path& file, std::wstring& error) {
    SecurityDescriptor sd;
    if (!ReadDacl(file, sd, error)) return false;
    if (HasOurEntry(sd.dacl)) return true;
    BYTE sid[SECURITY_MAX_SID_SIZE]{};
    DWORD sidSize = sizeof(sid);
    if (!CreateWellKnownSid(WinInteractiveSid, nullptr, sid, &sidSize)) { error = L"Windows couldn't name the INTERACTIVE group."; return false; }
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = core::kFileExecute;
    access.grfAccessMode = DENY_ACCESS;
    access.grfInheritance = NO_INHERITANCE;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    PACL updated = nullptr;
    DWORD result = SetEntriesInAclW(1, &access, sd.dacl, &updated);
    if (result != ERROR_SUCCESS) { error = L"Couldn't prepare the block for " + file.filename().wstring() + L" (error " + std::to_wstring(result) + L")."; return false; }
    result = WriteDacl(file, sd.sd, updated);
    LocalFree(updated);
    if (result != ERROR_SUCCESS) { error = L"Couldn't block " + file.filename().wstring() + L" (error " + std::to_wstring(result) + L")."; return false; }
    if (!IsBlocked(file)) { error = L"Windows didn't keep the block on " + file.filename().wstring() + L"."; return false; }
    return true;
}

bool Unblock(const std::filesystem::path& file, std::wstring& error) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return true;   // Gone with its permissions.
    SecurityDescriptor sd;
    if (!ReadDacl(file, sd, error)) return false;
    if (!HasOurEntry(sd.dacl)) return true;
    ACL_SIZE_INFORMATION size{};
    if (!GetAclInformation(sd.dacl, &size, sizeof(size), AclSizeInformation)) { error = L"Couldn't read the permissions of " + file.filename().wstring() + L"."; return false; }
    std::vector<BYTE> buffer(size.AclBytesInUse + 16);
    auto* updated = reinterpret_cast<PACL>(buffer.data());
    if (!InitializeAcl(updated, static_cast<DWORD>(buffer.size()), sd.dacl->AclRevision)) { error = L"Couldn't prepare the permissions of " + file.filename().wstring() + L"."; return false; }
    for (DWORD i = 0; i < sd.dacl->AceCount; ++i) {
        void* ace = nullptr;
        if (!GetAce(sd.dacl, i, &ace)) continue;
        if (IsOurs(ace)) continue;   // Only Flatline's own entry goes; everything else is copied as it was.
        if (!AddAce(updated, sd.dacl->AclRevision, MAXDWORD, ace, static_cast<const ACE_HEADER*>(ace)->AceSize)) {
            error = L"Couldn't copy the permissions of " + file.filename().wstring() + L".";
            return false;
        }
    }
    const DWORD result = WriteDacl(file, sd.sd, updated);
    if (result != ERROR_SUCCESS) { error = L"Couldn't unblock " + file.filename().wstring() + L" (error " + std::to_wstring(result) + L")."; return false; }
    if (IsBlocked(file)) { error = L"Windows kept the block on " + file.filename().wstring() + L"."; return false; }
    return true;
}

void StopWatch() {
    std::lock_guard lock(g_watchLock);
    if (g_watchStop) SetEvent(g_watchStop);
    if (g_watchThread.joinable()) g_watchThread.join();
    if (g_watchStop) { CloseHandle(g_watchStop); g_watchStop = nullptr; }
}

void Watch(const std::vector<SearchFolder>& folders, HWND window, UINT message) {
    StopWatch();
    if (folders.empty()) return;
    std::lock_guard lock(g_watchLock);
    g_watchStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_watchStop) return;
    HANDLE stop = g_watchStop;
    g_watchThread = std::thread([folders, window, message, stop] {
        struct Folder {
            HANDLE handle = INVALID_HANDLE_VALUE;
            HANDLE event = nullptr;
            OVERLAPPED overlapped{};
            alignas(DWORD) BYTE buffer[16384]{};
            bool subtree = false;
            ~Folder() {
                if (handle != INVALID_HANDLE_VALUE) {
                    DWORD bytes = 0;
                    if (CancelIoEx(handle, &overlapped) || GetLastError() != ERROR_NOT_FOUND) GetOverlappedResult(handle, &overlapped, &bytes, TRUE);
                    CloseHandle(handle);
                }
                if (event) CloseHandle(event);
            }
            bool Arm() {
                ResetEvent(event);
                overlapped = {};
                overlapped.hEvent = event;
                return ReadDirectoryChangesW(handle, buffer, sizeof(buffer), subtree ? TRUE : FALSE,
                                             FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE,
                                             nullptr, &overlapped, nullptr) != FALSE;
            }
        };
        std::vector<std::unique_ptr<Folder>> watched;
        for (const auto& f : folders) {
            if (watched.size() >= MAXIMUM_WAIT_OBJECTS - 4) break;
            auto w = std::make_unique<Folder>();
            w->subtree = f.depth > 0;
            w->handle = CreateFileW(f.path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
            if (w->handle == INVALID_HANDLE_VALUE) continue;
            w->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!w->event || !w->Arm()) {
                CloseHandle(w->handle);   // Nothing is pending: close it here, not in ~Folder.
                w->handle = INVALID_HANDLE_VALUE;
                continue;
            }
            watched.push_back(std::move(w));
        }
        std::vector<HANDLE> waits{stop};
        for (const auto& w : watched) waits.push_back(w->event);
        for (;;) {
            // Sleeps in Windows until a folder changes or Flatline stops the watch: no polling.
            const DWORD hit = WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(), FALSE, INFINITE);
            if (hit == WAIT_OBJECT_0 || hit == WAIT_FAILED || hit >= WAIT_OBJECT_0 + waits.size()) break;
            auto& w = *watched[hit - WAIT_OBJECT_0 - 1];
            DWORD bytes = 0;
            bool dll = false;
            if (GetOverlappedResult(w.handle, &w.overlapped, &bytes, FALSE)) {
                if (bytes == 0) dll = true;   // Too many changes to list: look anyway.
                for (DWORD offset = 0; bytes && offset < bytes;) {
                    const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(w.buffer + offset);
                    const std::wstring name = Lower(std::wstring(info->FileName, info->FileNameLength / sizeof(wchar_t)));
                    if (name.size() > 4 && name.compare(name.size() - 4, 4, L".dll") == 0) dll = true;
                    if (!info->NextEntryOffset) break;
                    offset += info->NextEntryOffset;
                }
            }
            if (dll) PostMessageW(window, message, 0, 0);
            if (!w.Arm()) {   // The folder went away: stop watching it.
                CloseHandle(w.handle);   // Nothing is pending after a failed read.
                w.handle = INVALID_HANDLE_VALUE;
                waits.erase(waits.begin() + (hit - WAIT_OBJECT_0));
                watched.erase(watched.begin() + (hit - WAIT_OBJECT_0 - 1));
                if (watched.empty()) break;
            }
        }
        watched.clear();   // ~Folder cancels the pending read and closes the handles.
    });
}

} // namespace spikebuster::overlayblock
