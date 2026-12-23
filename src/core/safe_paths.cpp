#include "core/safe_paths.h"

#include <cwctype>
#include <utility>

namespace spikebuster::core {
namespace {

// Lower case, backslashes, no slash at the end.
std::wstring Plain(std::wstring path) {
    for (auto& c : path) c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    while (!path.empty() && path.back() == L'\\') path.pop_back();
    return path;
}

bool HasParentStep(const std::wstring& plain) {
    size_t start = 0;
    while (start <= plain.size()) {
        size_t end = plain.find(L'\\', start);
        if (end == std::wstring::npos) end = plain.size();
        if (plain.compare(start, end - start, L"..") == 0) return true;
        start = end + 1;
    }
    return false;
}

bool IsFull(const std::wstring& plain) {
    return (plain.size() >= 2 && plain[1] == L':' && (plain.size() == 2 || plain[2] == L'\\')) || plain.rfind(L"\\\\", 0) == 0;
}

std::string Trimmed(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t\r");
    return first == std::string::npos ? std::string() : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

std::wstring Wide(const std::string& text) { return {text.begin(), text.end()}; }   // Only its first characters matter here.

} // namespace

bool PathInside(const std::wstring& folder, const std::wstring& path) {
    const std::wstring outer = Plain(folder), inner = Plain(path);
    if (!IsFull(outer) || !IsFull(inner) || HasParentStep(outer) || HasParentStep(inner)) return false;
    return inner.size() > outer.size() + 1 && inner.compare(0, outer.size(), outer) == 0 && inner[outer.size()] == L'\\';
}

bool IsNetworkPath(const std::wstring& path) {
    const size_t first = path.find_first_not_of(L" \t\"");
    if (first == std::wstring::npos) return false;
    const std::wstring plain = Plain(path.substr(first));
    if (plain.rfind(L"\\\\", 0) != 0) return false;
    // \\?\C:\folder is a folder on this PC.
    return !(plain.size() >= 6 && plain.compare(0, 4, L"\\\\?\\") == 0 && std::iswalpha(plain[4]) && plain[5] == L':');
}

std::string RestoredSettings(const std::string& ini, const std::string& currentReportFolder) {
    std::string out;
    size_t start = 0;
    while (start < ini.size()) {
        size_t end = ini.find('\n', start);
        end = end == std::string::npos ? ini.size() : end + 1;
        const std::string line = ini.substr(start, end - start);
        start = end;
        const size_t equals = line.find('=');
        std::string key = Trimmed(line.substr(0, equals));
        for (auto& c : key) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (equals != std::string::npos && key == "reportfolder") {
            const size_t last = line.find_last_not_of("\r\n");
            const std::string value = Trimmed(line.substr(equals + 1, last - equals));
            if (IsNetworkPath(Wide(value)) && value != currentReportFolder) continue;
        }
        if (equals != std::string::npos && key == "exp.overlayblock.files") {
            const size_t last = line.find_last_not_of("\r\n");
            const std::string value = line.substr(equals + 1, last - equals);
            std::string kept;
            for (size_t at = 0; at <= value.size();) {
                size_t bar = value.find('|', at);
                if (bar == std::string::npos) bar = value.size();
                const std::string file = value.substr(at, bar - at);
                if (!Trimmed(file).empty() && !IsNetworkPath(Wide(file))) kept += (kept.empty() ? "" : "|") + file;
                at = bar + 1;
            }
            if (!kept.empty()) out += line.substr(0, equals + 1) + kept + "\n";
            continue;
        }
        out += line;
    }
    return out;
}

std::wstring TaskCommand(const std::wstring& xml) {
    static const std::wstring open = L"<Command>", close = L"</Command>";
    const size_t start = xml.find(open);
    if (start == std::wstring::npos) return {};
    const size_t end = xml.find(close, start);
    if (end == std::wstring::npos) return {};
    std::wstring text = xml.substr(start + open.size(), end - start - open.size());
    for (const auto& [from, to] : {std::pair<const wchar_t*, const wchar_t*>{L"&quot;", L"\""}, {L"&apos;", L"'"}, {L"&lt;", L"<"}, {L"&gt;", L">"}, {L"&amp;", L"&"}}) {
        const std::wstring code = from;
        for (size_t at = text.find(code); at != std::wstring::npos; at = text.find(code, at + 1)) text.replace(at, code.size(), to);
    }
    const size_t first = text.find_first_not_of(L" \t\r\n\"");
    if (first == std::wstring::npos) return {};
    return text.substr(first, text.find_last_not_of(L" \t\r\n\"") - first + 1);
}

bool TaskFollowsThisCopy(bool taskCopyProtected, bool taskCopyExists, bool thisCopyProtected) {
    return thisCopyProtected || !taskCopyProtected || !taskCopyExists;
}

} // namespace spikebuster::core
