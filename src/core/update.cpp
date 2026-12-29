#include "update.h"

#include <cctype>
#include <cstdio>

namespace spikebuster::core {

bool AutoCheckDue(bool enabled, long long lastCheck, long long now) {
    if (!enabled) return false;
    return lastCheck <= 0 || lastCheck > now || now - lastCheck >= kAutoCheckIntervalSeconds;
}

std::wstring UpdateButtonText(UpdateWork work, const std::wstring& found) {
    if (work == UpdateWork::Checking) return L"Checking\u2026";
    if (work == UpdateWork::Downloading) return L"Downloading\u2026";
    return found.empty() ? L"Check for updates" : L"Update to " + found.substr(0, found.find(L' '));   // The dialog names the channel.
}

bool AutoNoticeWanted(UpdateOffer offer) { return offer == UpdateOffer::Newer; }

namespace {

// Finds "key" at the top level of a flat JSON object and reads its string value.
std::optional<std::string> StringField(const std::string& json, const char* key) {
    const std::string quoted = std::string("\"") + key + "\"";
    size_t at = 0;
    while ((at = json.find(quoted, at)) != std::string::npos) {
        size_t p = at + quoted.size();
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != ':') { at = p; continue; }
        ++p;
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != '"') return std::nullopt;
        ++p;
        std::string value;
        while (p < json.size() && json[p] != '"') {
            char c = json[p++];
            if (c == '\\') {
                if (p >= json.size()) return std::nullopt;
                const char e = json[p++];
                switch (e) {
                case 'n': value += '\n'; break;
                case 'r': break;
                case 't': value += '\t'; break;
                case '"': case '\\': case '/': value += e; break;
                case 'u': {
                    if (p + 4 > json.size()) return std::nullopt;
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = json[p++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                        else return std::nullopt;
                    }
                    // UTF-8 for the basic plane (surrogate pairs are not expected in notes).
                    if (code < 0x80) value += static_cast<char>(code);
                    else if (code < 0x800) { value += static_cast<char>(0xC0 | (code >> 6)); value += static_cast<char>(0x80 | (code & 0x3F)); }
                    else { value += static_cast<char>(0xE0 | (code >> 12)); value += static_cast<char>(0x80 | ((code >> 6) & 0x3F)); value += static_cast<char>(0x80 | (code & 0x3F)); }
                    break;
                }
                default: return std::nullopt;
                }
            } else {
                value += c;
            }
        }
        if (p >= json.size()) return std::nullopt;
        return value;
    }
    return std::nullopt;
}

} // namespace

std::optional<std::array<int, 3>> ParseVersion(const std::string& text) {
    std::array<int, 3> parts{};
    size_t i = 0, part = 0;
    if (!text.empty() && (text[0] == 'v' || text[0] == 'V')) i = 1;
    bool digits = false;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c >= '0' && c <= '9') {
            if (parts[part] > 100000) return std::nullopt;
            parts[part] = parts[part] * 10 + (c - '0');
            digits = true;
        } else if (c == '.' && digits && part < 2) {
            ++part;
            digits = false;
        } else {
            return std::nullopt;
        }
    }
    if (!digits) return std::nullopt;
    return parts;
}

int CompareVersions(const std::string& a, const std::string& b) {
    const auto x = ParseVersion(a).value_or(std::array<int, 3>{});
    const auto y = ParseVersion(b).value_or(std::array<int, 3>{});
    for (size_t i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

bool SafeZipName(const std::string& name) {
    if (name.size() < 5 || name.size() > 100 || name.rfind("Flatline-", 0) != 0) return false;
    if (name.compare(name.size() - 4, 4, ".zip") != 0) return false;
    for (char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')) return false;
    return name.find("..") == std::string::npos;
}

std::optional<UpdateInfo> ParseLatestJson(const std::string& json) {
    UpdateInfo info;
    const auto version = StringField(json, "version");
    const auto zip = StringField(json, "zip");
    if (!version || !zip || !ParseVersion(*version) || !SafeZipName(*zip)) return std::nullopt;
    info.version = *version;
    info.zip = *zip;
    info.notes = StringField(json, "notes").value_or("");
    info.sha256 = StringField(json, "sha256").value_or("");
    for (auto& c : info.sha256) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (!info.sha256.empty()) {
        if (info.sha256.size() != 64) return std::nullopt;
        for (char c : info.sha256) if (!std::isxdigit(static_cast<unsigned char>(c))) return std::nullopt;
    }
    return info;
}

const char* LatestFileName(UpdateChannel channel) {
    return channel == UpdateChannel::Experimental ? "latest-experimental.json" : "latest.json";
}

bool IsExperimentalZip(const std::string& name) {
    static const std::string kEnd = "-experimental-portable.zip";
    return SafeZipName(name) && name.size() > kEnd.size() && name.compare(name.size() - kEnd.size(), kEnd.size(), kEnd) == 0;
}

UpdateOffer DecideUpdate(const std::string& current, bool runningExperimental, UpdateChannel channel, const UpdateInfo& info) {
    const bool wantExperimental = channel == UpdateChannel::Experimental;
    if (IsExperimentalZip(info.zip) != wantExperimental) return UpdateOffer::Mismatch;
    const int order = CompareVersions(info.version, current);
    if (runningExperimental == wantExperimental) return order > 0 ? UpdateOffer::Newer : UpdateOffer::None;
    // Going back to Stable is always offered, even when Stable's version is the same or lower.
    if (!wantExperimental) return UpdateOffer::SwitchChannel;
    // To Experimental only when it isn't older than this copy (each publish builds both from one commit).
    return order >= 0 ? UpdateOffer::SwitchChannel : UpdateOffer::None;
}

std::wstring BuildsFileUrl(BuildsSource source, const std::wstring& repo, const std::wstring& name) {
    if (source == BuildsSource::Plain) return L"https://raw.githubusercontent.com/" + repo + L"/builds/" + name;
    return L"https://api.github.com/repos/" + repo + L"/contents/" + name + L"?ref=builds";
}

bool DownloadVerified(const std::string& published, const std::string& actual) {
    return !published.empty() && published == actual;
}

std::string HexDigest(const unsigned char* bytes, size_t size) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) { out += kHex[bytes[i] >> 4]; out += kHex[bytes[i] & 15]; }
    return out;
}

bool ExperimentalChannelEmpty(const std::optional<UpdateInfo>& experimental, const UpdateInfo& stable) {
    return !experimental || CompareVersions(experimental->version, stable.version) < 0;
}

bool ExperimentalFileMayBeBehind(const std::optional<UpdateInfo>& experimental, const UpdateInfo& stable, bool limited) {
    return limited && experimental && ExperimentalChannelEmpty(experimental, stable);
}

std::wstring NoExperimentalText() {
    return L"No experimental features right now, so this gives you the Stable build.";
}

std::wstring ToExperimentalText(const std::wstring& installed, const std::wstring& offered) {
    return L"You have Flatline " + installed + L" (Stable). This installs the Experimental build" +
           (installed == offered ? L" of the same version" : L" " + offered) + L", which adds features that are still being tested.";
}

} // namespace spikebuster::core
