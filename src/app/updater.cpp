#include "updater.h"

#include "../core/safe_paths.h"
#include "../core/test_switches.h"

#include <winhttp.h>
#include <bcrypt.h>
#include <restartmanager.h>
#include <array>
#include <cwctype>
#include <fstream>
#include <sstream>

namespace spikebuster::updater {
namespace {

std::filesystem::path g_data;

std::filesystem::path IniPath() { return g_data / L"update.ini"; }
std::filesystem::path StagingFolder() { return g_data / L"update"; }
std::filesystem::path SwappedList() { return StagingFolder() / L"swapped.txt"; }

std::wstring Widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// --- HTTP -------------------------------------------------------------------

struct Response {
    DWORD status = 0;
    std::string body;
    std::wstring location;
    DWORD error = 0;   // WinHTTP error when no response came.
};

// 1.79: the check at start gives up sooner than a click does (5 s to connect, 8 s to read).
thread_local bool t_quick = false;

Response Get(const std::wstring& url, const wchar_t* accept) {
    Response response;
    URL_COMPONENTS parts{sizeof(parts)};
    wchar_t host[256]{}, path[2048]{};
    parts.lpszHostName = host; parts.dwHostNameLength = 255;
    parts.lpszUrlPath = path; parts.dwUrlPathLength = 2047;
    wchar_t extra[1024]{};
    parts.lpszExtraInfo = extra; parts.dwExtraInfoLength = 1023;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) { response.error = ERROR_WINHTTP_INVALID_URL; return response; }
    HINTERNET session = WinHttpOpen(L"Flatline-update-check", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { response.error = GetLastError(); return response; }
    if (t_quick) WinHttpSetTimeouts(session, 5000, 5000, 8000, 8000);
    else WinHttpSetTimeouts(session, 15000, 15000, 60000, 60000);
    HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
    const std::wstring object = std::wstring(path) + extra;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (request) {
        // Redirects are followed by hand (GetBuildsFile and FetchText allow a few hops).
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
        std::wstring headers = std::wstring(L"Accept: ") + accept + L"\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
        if (WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            DWORD size = sizeof(response.status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &response.status, &size, WINHTTP_NO_HEADER_INDEX);
            wchar_t location[2048]{};
            DWORD locationSize = sizeof(location);
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &locationSize, WINHTTP_NO_HEADER_INDEX)) response.location = location;
            for (;;) {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(request, &available) || !available) break;
                if (response.body.size() + available > 200u * 1024 * 1024) { response.error = ERROR_WINHTTP_RESPONSE_DRAIN_OVERFLOW; break; }
                const size_t at = response.body.size();
                response.body.resize(at + available);
                DWORD read = 0;
                if (!WinHttpReadData(request, response.body.data() + at, available, &read)) { response.error = GetLastError(); break; }
                response.body.resize(at + read);
            }
        } else {
            response.error = GetLastError();
        }
    } else {
        response.error = GetLastError();
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return response;
}

// This thread's check or install has been told that the API's limit is reached (each runs on its own thread).
thread_local bool t_limited = false;

// A file on the builds branch, raw: from GitHub's API, or from the plain address once the API's limit is reached.
Response GetBuildsFile(const std::wstring& name) {
    return core::GetFromBuilds([&](core::BuildsSource source) {
        // Tests only: FLATLINE_TEST_BUILDS gives the update information from a folder and nothing else: any other file
        // (a zip) is "not found", so a test never reaches GitHub or downloads a build. A file named "limited" in that
        // folder makes the API answer that its limit is reached.
        const std::wstring testFolder = TestSwitchPath(L"FLATLINE_TEST_BUILDS");
        if (!testFolder.empty()) {
            Response local;
            std::error_code ec;
            if (source == core::BuildsSource::Api && std::filesystem::exists(std::filesystem::path(testFolder) / L"limited", ec)) {
                local.status = 403;
                return local;
            }
            std::ifstream in;
            if (core::TestBuildsFileAllowed(name)) in.open(std::filesystem::path(testFolder) / name, std::ios::binary);
            local.status = in.is_open() ? 200 : 404;
            std::ostringstream text;
            if (in.is_open()) { text << in.rdbuf(); local.body = text.str(); }
            return local;
        }
        Response response = Get(core::BuildsFileUrl(source, kRepo, name), L"application/vnd.github.raw+json");
        for (int hop = 0; hop < 3 && (response.status == 301 || response.status == 302 || response.status == 307) && !response.location.empty(); ++hop)
            response = Get(response.location, L"application/octet-stream");
        return response;
    }, t_limited);
}

std::wstring Problem(const Response& response, const wchar_t* what) {
    if (!response.status) return L"Flatline couldn't reach GitHub. Check the internet connection and try again.";
    if (core::GitHubLimited(response.status)) return L"GitHub is limiting requests right now. Try again in an hour.";
    if (response.status == 404) return std::wstring(L"No ") + what + L" was found on GitHub. Try again later.";
    return L"GitHub answered with error " + std::to_wstring(response.status) + L".";
}

bool Sha256(const std::string& data, std::string& hex) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    std::array<unsigned char, 32> digest{};
    const bool ok = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()), digest.data(), 32) == 0;
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (ok) hex = core::HexDigest(digest.data(), digest.size());
    return ok;
}

bool RunHidden(std::wstring commandLine, const std::filesystem::path& folder, DWORD timeoutMs) {
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(), &startup, &process)) return false;
    CloseHandle(process.hThread);
    const bool finished = WaitForSingleObject(process.hProcess, timeoutMs) == WAIT_OBJECT_0;
    DWORD code = 1;
    if (finished) GetExitCodeProcess(process.hProcess, &code); else TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hProcess);
    return finished && code == 0;
}

std::filesystem::path OldName(const std::filesystem::path& file) { return file.wstring() + L".old"; }

// True for "<name>.old" and "<name>.old1".."<name>.old9": copies an update set aside.
bool IsOldCopy(const std::wstring& file) {
    const auto dot = file.rfind(L".old");
    if (dot == std::wstring::npos || dot == 0) return false;
    const std::wstring tail = file.substr(dot + 4);
    return tail.empty() || (tail.size() == 1 && tail[0] >= L'1' && tail[0] <= L'9');
}

// A free name to set the current file aside. A copy from an earlier update that is
// still loaded somewhere can't be deleted, so the next free number is used instead.
std::filesystem::path FreeOldName(const std::filesystem::path& target) {
    std::error_code ec;
    for (int i = 0; i <= 9; ++i) {
        const std::filesystem::path name = target.wstring() + L".old" + (i ? std::to_wstring(i) : std::wstring());
        if (!std::filesystem::exists(name, ec)) return name;
        if (std::filesystem::remove(name, ec)) return name;
    }
    return {};
}

// Renaming works while a DLL is loaded; antivirus scans can block it for a moment.
bool MoveAside(const std::filesystem::path& from, const std::filesystem::path& to) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        Sleep(300);
    }
    return false;
}

// Names the programs that have a file open, from Windows' Restart Manager.
std::wstring WhoHolds(const std::filesystem::path& file) {
    DWORD session = 0;
    WCHAR key[CCH_RM_SESSION_KEY + 1]{};
    if (RmStartSession(&session, 0, key) != ERROR_SUCCESS) return {};
    std::wstring names;
    LPCWSTR path = file.c_str();
    if (RmRegisterResources(session, 1, &path, 0, nullptr, 0, nullptr) == ERROR_SUCCESS) {
        UINT needed = 0, count = 0;
        DWORD reasons = 0;
        std::vector<RM_PROCESS_INFO> info;
        DWORD result = ERROR_MORE_DATA;
        for (int tries = 0; result == ERROR_MORE_DATA && tries < 3; ++tries) {
            info.resize(needed + 4);
            count = static_cast<UINT>(info.size());
            result = RmGetList(session, &needed, &count, info.data(), &reasons);
        }
        if (result == ERROR_SUCCESS) {
            for (UINT i = 0; i < count && i < 4; ++i) {
                std::wstring app = info[i].strAppName;
                if (app.empty()) app = L"process";
                if (!names.empty()) names += L", ";
                names += app + L" (process " + std::to_wstring(info[i].Process.dwProcessId) + L")";
            }
        }
    }
    RmEndSession(session);
    return names;
}

} // namespace

std::wstring TestSwitch(const wchar_t* name) {
    std::array<wchar_t, 1024> value{};
    const DWORD length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
    return length && length < value.size() ? std::wstring(value.data(), length) : std::wstring();
}

std::wstring TestSwitchPath(const wchar_t* name) {
    const std::wstring value = TestSwitch(name);
    if (value.empty()) return {};
    std::array<wchar_t, 32768> exe{};
    const DWORD length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size()) return {};
    std::error_code ec;   // Real paths, so a link inside the folder can't lead out of it.
    const auto folder = std::filesystem::weakly_canonical(std::filesystem::path(exe.data()).parent_path(), ec);
    if (ec) return {};
    const auto path = std::filesystem::weakly_canonical(value, ec);
    return !ec && core::PathInside(folder.wstring(), path.wstring()) ? path.wstring() : std::wstring();
}

void SetDataFolder(std::filesystem::path folder) { g_data = std::move(folder); }

bool FetchText(const std::wstring& url, std::string& body, std::wstring& error) {
    Response response = Get(url, L"text/plain");
    // One redirect, to another https address.
    if ((response.status == 301 || response.status == 302 || response.status == 307 || response.status == 308) && !response.location.empty())
        response = Get(response.location, L"text/plain");
    if (response.status == 200 && !response.body.empty()) {
        body = std::move(response.body);
        return true;
    }
    error = response.status ? L"The list's site answered with error " + std::to_wstring(response.status) + L"."
                            : L"No connection to the list's site.";
    return false;
}

void ForgetOldToken() {
    // Builds from before 1.59 kept an encrypted access token here; nothing else ever used this file.
    std::error_code ec;
    std::filesystem::remove(IniPath(), ec);
}

void SetQuickTimeouts(bool on) { t_quick = on; }

CheckResult Check(const std::string& currentVersion, bool runningExperimental, core::UpdateChannel channel) {
    CheckResult result;
    std::optional<core::UpdateInfo> info;
    if (channel == core::UpdateChannel::Experimental) {
        // 1.70: Experimental is only published while experimental features exist. With none, the
        // channel gives Stable (core::ExperimentalChannelEmpty) and the result says so.
        const Response exp = GetBuildsFile(Widen(core::LatestFileName(channel)));
        std::optional<core::UpdateInfo> expInfo;
        if (exp.status == 200) {
            expInfo = core::ParseLatestJson(exp.body);
            if (!expInfo) { result.message = L"The update information on GitHub couldn't be read."; return result; }
        } else if (exp.status != 404) {
            result.message = Problem(exp, L"update information");
            return result;
        }
        const Response stable = GetBuildsFile(Widen(core::LatestFileName(core::UpdateChannel::Stable)));
        const auto stableInfo = stable.status == 200 ? core::ParseLatestJson(stable.body) : std::nullopt;
        if (!expInfo && !stableInfo) {
            result.message = stable.status == 200 ? L"The update information on GitHub couldn't be read." : Problem(stable, L"update information");
            return result;
        }
        if (stableInfo && core::ExperimentalFileMayBeBehind(expInfo, *stableInfo, t_limited)) {
            result.message = L"GitHub is still updating its files. Check for updates again in 5 minutes.";
            return result;
        }
        if (stableInfo && core::ExperimentalChannelEmpty(expInfo, *stableInfo)) {
            channel = core::UpdateChannel::Stable;
            result.noExperimentalFeatures = true;
            info = stableInfo;
        } else {
            info = expInfo;
        }
    } else {
        const Response response = GetBuildsFile(Widen(core::LatestFileName(channel)));
        if (response.status != 200) { result.message = Problem(response, L"update information"); return result; }
        info = core::ParseLatestJson(response.body);
        if (!info) { result.message = L"The update information on GitHub couldn't be read."; return result; }
    }
    result.info = *info;
    switch (core::DecideUpdate(currentVersion, runningExperimental, channel, *info)) {
    case core::UpdateOffer::None: result.state = CheckResult::State::UpToDate; break;
    case core::UpdateOffer::Newer: result.state = CheckResult::State::Newer; break;
    case core::UpdateOffer::SwitchChannel: result.state = CheckResult::State::SwitchChannel; break;
    case core::UpdateOffer::Mismatch: result.message = L"The update information on GitHub names the wrong kind of build, so nothing was offered."; break;
    }
    return result;
}

bool Install(const core::UpdateInfo& info, const std::filesystem::path& appFolder, const std::filesystem::path& profiles, std::wstring& error) {
    if (info.sha256.empty()) { error = L"This update has no published SHA-256 to check the download against, so it was not installed. Try again later."; return false; }
    std::error_code ec;
    const auto staging = StagingFolder();
    std::filesystem::remove_all(staging, ec);
    std::filesystem::create_directories(staging / L"new", ec);
    if (ec) { error = L"Flatline couldn't create its update folder."; return false; }
    // 1. Download.
    const Response response = GetBuildsFile(Widen(info.zip));
    // Each publish replaces the zip, so a missing one means the offer was already out of date.
    if (response.status == 404) { error = L"A newer version has just replaced this one. Check for updates again in 5 minutes."; return false; }
    if (response.status != 200 || response.body.empty()) { error = Problem(response, L"portable zip"); return false; }
    // 2. Verify.
    std::string actual;
    if (!Sha256(response.body, actual) || !core::DownloadVerified(info.sha256, actual)) { error = L"The download doesn't match its published SHA-256, so it was not installed."; return false; }
    const auto zip = staging / Widen(info.zip);
    {
        std::ofstream file(zip, std::ios::binary | std::ios::trunc);
        file.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
        if (!file) { error = L"Flatline couldn't save the download."; return false; }
    }
    // 3. Unpack with Windows' own tar.exe and check the result.
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring tar = L"\"" + (std::filesystem::path(system) / L"tar.exe").wstring() + L"\" -xf \"" + zip.wstring() + L"\" -C \"" + (staging / L"new").wstring() + L"\"";
    if (!RunHidden(tar, staging, 60000) || !std::filesystem::exists(staging / L"new" / L"Flatline.exe", ec)) {
        error = L"The update couldn't be unpacked (it has no Flatline.exe).";
        return false;
    }
    // Only plain files at the top of the zip are installed.
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(staging / L"new", ec))
        if (entry.is_regular_file()) files.push_back(entry.path().filename());
    // 4. Back up the settings.
    if (std::filesystem::exists(profiles, ec)) {
        const auto backup = g_data / L"settings.pre-update";
        std::filesystem::remove_all(backup, ec);
        std::filesystem::copy(profiles, backup, std::filesystem::copy_options::recursive, ec);
        if (ec) { error = L"Flatline couldn't back up your settings, so the update was not installed."; return false; }
    }
    // 5. Swap: rename each current file to *.old (works while it runs), move the new one in.
    std::wofstream list(SwappedList(), std::ios::trunc);
    std::vector<std::filesystem::path> done;
    for (const auto& name : files) {
        const auto target = appFolder / name;
        const bool had = std::filesystem::exists(target, ec);
        const auto aside = had ? FreeOldName(target) : std::filesystem::path();
        if (had && (aside.empty() || !MoveAside(target, aside))) {
            const std::wstring holders = WhoHolds(target);
            error = holders.empty()
                ? L"Flatline couldn't replace " + name.wstring() + L". Another program has it open. Restart Windows, then try again before starting a game."
                : L"Flatline couldn't replace " + name.wstring() + L" because " + holders + L" is using it. Close that program, then try again.";
            list.close();
            RollBack(appFolder);
            return false;
        }
        list << name.wstring() << (had ? L"|old|" + aside.filename().wstring() : std::wstring(L"|new")) << L"\n";
        list.flush();
        if (!MoveFileExW((staging / L"new" / name).c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            error = L"Flatline couldn't install " + name.wstring() + L".";
            list.close();
            RollBack(appFolder);
            return false;
        }
    }
    return true;
}

void RollBack(const std::filesystem::path& appFolder) {
    std::wifstream list(SwappedList());
    std::wstring line;
    std::error_code ec;
    while (std::getline(list, line)) {
        const auto bar = line.find(L'|');
        if (bar == std::wstring::npos) continue;
        const auto target = appFolder / line.substr(0, bar);
        const std::wstring kind = line.substr(bar + 1);
        if (kind.rfind(L"old", 0) == 0) {
            const auto aside = kind.size() > 4 ? appFolder / kind.substr(4) : OldName(target);   // "old|<file>"; older lists: "old".
            if (std::filesystem::exists(aside, ec)) MoveFileExW(aside.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
        } else {
            std::filesystem::remove(target, ec);
        }
    }
    list.close();
    std::filesystem::remove_all(StagingFolder(), ec);
}

bool CleanUpAfterUpdate(const std::filesystem::path& appFolder) {
    std::error_code ec;
    const bool updated = std::filesystem::exists(SwappedList(), ec);
    // Every set-aside copy goes, not only this update's: one still loaded in a
    // program stays until a later start.
    bool left = false;
    for (const auto& entry : std::filesystem::directory_iterator(appFolder, ec)) {
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc) || !IsOldCopy(entry.path().filename().wstring())) continue;
        if (!std::filesystem::remove(entry.path(), fileEc)) left = true;
    }
    if (updated && !left) std::filesystem::remove_all(StagingFolder(), ec);
    return updated;
}

} // namespace spikebuster::updater
