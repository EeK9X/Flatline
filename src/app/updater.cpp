#include "updater.h"

#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <restartmanager.h>
#include <array>
#include <cwctype>
#include <fstream>
#include <map>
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

std::string Narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// --- Token (DPAPI, current user) -------------------------------------------

std::map<std::string, std::string> ReadIni() {
    std::map<std::string, std::string> values;
    std::ifstream file(IniPath());
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto equals = line.find('=');
        if (equals == std::string::npos || line[0] == ';') continue;
        values[line.substr(0, equals)] = line.substr(equals + 1);
    }
    return values;
}

bool WriteIni(const std::map<std::string, std::string>& values) {
    std::error_code ec;
    if (values.empty()) { std::filesystem::remove(IniPath(), ec); return true; }
    std::filesystem::create_directories(g_data, ec);
    std::ofstream file(IniPath(), std::ios::trunc);
    file << "; Flatline update check. TokenEnc is encrypted for this Windows user only.\n";
    for (const auto& [key, value] : values) file << key << '=' << value << '\n';
    return static_cast<bool>(file);
}

std::string Encrypt(const std::wstring& token) {
    const std::string plain = Narrow(token);
    DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))}, out{};
    if (!CryptProtectData(&in, L"Flatline update token", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::string hex = core::HexDigest(out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return hex;
}

std::wstring Decrypt(const std::string& hex) {
    if (hex.empty() || hex.size() % 2) return {};
    std::string bytes;
    for (size_t i = 0; i < hex.size(); i += 2) bytes += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
    DATA_BLOB in{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::wstring token = Widen(std::string(reinterpret_cast<const char*>(out.pbData), out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return token;
}

std::wstring LoadToken() {
    auto values = ReadIni();
    // A plain-text token from a hand-edited file is encrypted, then the plain copy is removed.
    if (const auto plain = values.find("Token"); plain != values.end()) {
        const std::string encrypted = plain->second.empty() ? std::string() : Encrypt(Widen(plain->second));
        values.erase(plain);
        if (!encrypted.empty()) values["TokenEnc"] = encrypted;
        WriteIni(values);
    }
    const auto it = values.find("TokenEnc");
    return it == values.end() ? std::wstring() : Decrypt(it->second);
}

// --- HTTP -------------------------------------------------------------------

struct Response {
    DWORD status = 0;
    std::string body;
    std::wstring location;
    DWORD error = 0;   // WinHTTP error when no response came.
};

Response Get(const std::wstring& url, const std::wstring& token, const wchar_t* accept) {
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
    WinHttpSetTimeouts(session, 15000, 15000, 60000, 60000);
    HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
    const std::wstring object = std::wstring(path) + extra;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (request) {
        // Redirects are followed by hand, so the token never goes to another host.
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
        std::wstring headers = std::wstring(L"Accept: ") + accept + L"\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
        if (!token.empty()) headers += L"Authorization: Bearer " + token + L"\r\n";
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

// A file on the builds branch, raw. Follows one redirect (to GitHub's file host) without the token.
Response GetBuildsFile(const std::wstring& name, const std::wstring& token) {
    const std::wstring url = std::wstring(L"https://api.github.com/repos/") + kRepo + L"/contents/" + name + L"?ref=builds";
    Response response = Get(url, token, L"application/vnd.github.raw+json");
    for (int hop = 0; hop < 3 && (response.status == 301 || response.status == 302 || response.status == 307) && !response.location.empty(); ++hop)
        response = Get(response.location, L"", L"application/octet-stream");
    return response;
}

std::wstring Problem(const Response& response, bool haveToken, const wchar_t* what) {
    if (!response.status) return L"Flatline couldn't reach GitHub. Check the internet connection and try again.";
    if (response.status == 401) return L"GitHub refused the access token. It may have expired: create a new one and save it here.";
    if (response.status == 403) return L"GitHub refused the request (the token may lack Contents: read for this repository, or the hourly limit was reached).";
    if (response.status == 404)
        return haveToken ? std::wstring(L"No ") + what + L" was found. Either no build is published yet, or the token can't read this repository."
                         : L"The Flatline repository is private. Save a GitHub access token below first.";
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

void SetDataFolder(std::filesystem::path folder) { g_data = std::move(folder); }

bool FetchText(const std::wstring& url, std::string& body, std::wstring& error) {
    Response response = Get(url, std::wstring(), L"text/plain");
    // One redirect, to another https address (the token is never sent here).
    if ((response.status == 301 || response.status == 302 || response.status == 307 || response.status == 308) && !response.location.empty())
        response = Get(response.location, std::wstring(), L"text/plain");
    if (response.status == 200 && !response.body.empty()) {
        body = std::move(response.body);
        return true;
    }
    error = response.status ? L"The list's site answered with error " + std::to_wstring(response.status) + L"."
                            : L"No connection to the list's site.";
    return false;
}

bool HasToken() { return !LoadToken().empty(); }

bool SaveToken(const std::wstring& token, std::wstring& error) {
    std::wstring trimmed;
    for (wchar_t c : token) if (!iswspace(c)) trimmed += c;
    if (trimmed.size() < 20) { error = L"That doesn't look like a GitHub token. Paste the whole token, starting with github_pat_."; return false; }
    const std::string encrypted = Encrypt(trimmed);
    SecureZeroMemory(trimmed.data(), trimmed.size() * sizeof(wchar_t));
    if (encrypted.empty()) { error = L"Windows couldn't encrypt the token."; return false; }
    auto values = ReadIni();
    values.erase("Token");
    values["TokenEnc"] = encrypted;
    if (!WriteIni(values)) { error = L"Flatline couldn't save the token in its Data folder."; return false; }
    return true;
}

void RemoveToken() {
    auto values = ReadIni();
    values.erase("Token");
    values.erase("TokenEnc");
    WriteIni(values);
}

CheckResult Check(const std::string& currentVersion, bool runningExperimental, core::UpdateChannel channel) {
    CheckResult result;
    const std::wstring token = LoadToken();
    const bool experimental = channel == core::UpdateChannel::Experimental;
    const Response response = GetBuildsFile(Widen(core::LatestFileName(channel)), token);
    if (experimental && response.status == 404 && !token.empty()) {
        result.message = L"There's no Experimental build right now. Choose Stable to get the newest build.";
        return result;
    }
    if (response.status != 200) { result.message = Problem(response, !token.empty(), L"update information"); return result; }
    const auto info = core::ParseLatestJson(response.body);
    if (!info) { result.message = L"The update information on GitHub couldn't be read."; return result; }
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
    std::error_code ec;
    const auto staging = StagingFolder();
    std::filesystem::remove_all(staging, ec);
    std::filesystem::create_directories(staging / L"new", ec);
    if (ec) { error = L"Flatline couldn't create its update folder."; return false; }
    // 1. Download.
    const std::wstring token = LoadToken();
    const Response response = GetBuildsFile(Widen(info.zip), token);
    if (response.status != 200 || response.body.empty()) { error = Problem(response, !token.empty(), L"portable zip"); return false; }
    // 2. Verify.
    if (!info.sha256.empty()) {
        std::string actual;
        if (!Sha256(response.body, actual) || actual != info.sha256) { error = L"The download doesn't match its published SHA-256, so it was not installed."; return false; }
    }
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
