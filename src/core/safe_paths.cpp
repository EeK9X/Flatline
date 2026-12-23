#include "core/safe_paths.h"

#include "core/text.h"

#include <algorithm>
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

// Flatline.ini holds one byte per letter (LoadSettings and SaveSettings read and write it that way).
std::wstring Wide(const std::string& bytes) {
    std::wstring text;
    for (const char c : bytes) text += static_cast<wchar_t>(static_cast<unsigned char>(c));
    return text;
}

} // namespace

bool PathInside(const std::wstring& folder, const std::wstring& path) {
    const std::wstring outer = Plain(folder), inner = Plain(path);
    if (!IsFull(outer) || !IsFull(inner) || HasParentStep(outer) || HasParentStep(inner)) return false;
    return inner.size() > outer.size() + 1 && inner.compare(0, outer.size(), outer) == 0 && inner[outer.size()] == L'\\';
}

bool IsLocalPath(const std::wstring& path) {
    const std::wstring plain = Plain(Trim(path));
    const size_t at = plain.rfind(L"\\\\?\\", 0) == 0 ? 4 : 0;
    return plain.size() >= at + 2 && plain[at] >= L'a' && plain[at] <= L'z' && plain[at + 1] == L':' &&
           (plain.size() == at + 2 || plain[at + 2] == L'\\');
}

std::string RestoredSettings(const std::string& ini, const std::wstring& currentReportFolder) {
    std::string out;
    for (size_t start = 0; start < ini.size();) {
        const size_t newline = ini.find('\n', start), end = newline == std::string::npos ? ini.size() : newline + 1;
        const std::string line = ini.substr(start, end - start);
        start = end;
        const size_t equals = line.find('=');
        if (equals == std::string::npos) { out += line; continue; }
        const std::wstring key = Lower(Trim(Wide(line.substr(0, equals)))), value = Trim(Wide(line.substr(equals + 1)));
        if (key == L"reportfolder") {
            if (value.empty() || IsLocalPath(value) || Plain(value) == Plain(currentReportFolder)) out += line;
        } else if (key == L"exp.overlayblock.files") {
            std::string kept;
            std::string rest = line.substr(equals + 1);
            while (!rest.empty() && (rest.back() == '\n' || rest.back() == '\r')) rest.pop_back();
            for (size_t at = 0; at <= rest.size();) {
                const size_t bar = std::min(rest.find('|', at), rest.size());
                const std::string file = rest.substr(at, bar - at);
                if (IsLocalPath(Wide(file))) kept += (kept.empty() ? "" : "|") + file;
                at = bar + 1;
            }
            if (kept == rest) out += line;
            else if (!kept.empty()) out += line.substr(0, equals + 1) + kept + "\n";
        } else out += line;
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
