#include "background_apps.h"

#include <cwctype>

#include "overlays.h"

namespace spikebuster::core {

std::wstring ExeFromCommand(const std::wstring& command) {
    std::wstring path;
    size_t i = 0;
    while (i < command.size() && std::iswspace(command[i])) ++i;
    if (i < command.size() && command[i] == L'"') {
        const size_t end = command.find(L'"', i + 1);
        path = command.substr(i + 1, end == std::wstring::npos ? std::wstring::npos : end - i - 1);
    } else {
        // Unquoted: up to ".exe" when there is one (paths with spaces), else the first word.
        std::wstring lower = command.substr(i);
        for (auto& c : lower) c = static_cast<wchar_t>(std::towlower(c));
        const size_t exe = lower.find(L".exe");
        if (exe != std::wstring::npos) path = command.substr(i, exe + 4);
        else {
            const size_t space = command.find_first_of(L" \t", i);
            path = command.substr(i, space == std::wstring::npos ? std::wstring::npos : space - i);
        }
    }
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring file = slash == std::wstring::npos ? path : path.substr(slash + 1);
    for (auto& c : file) c = static_cast<wchar_t>(std::towlower(c));
    return file;
}

std::optional<std::wstring> BackgroundAppFromCommand(const std::wstring& command) {
    const auto exe = ExeFromCommand(command);
    if (exe.empty()) return std::nullopt;
    return SensorAppFromProcess(exe);
}

bool UndoMayChange(const std::wstring& command) { return BackgroundAppFromCommand(command).has_value(); }

bool NoteSafe(const std::wstring& field) { return field.find_first_of(L"|;\n\r") == std::wstring::npos; }

namespace {

std::vector<std::wstring> Split(const std::wstring& text, wchar_t separator) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (;;) {
        const size_t end = text.find(separator, start);
        parts.push_back(text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return parts;
}

bool Clean(const std::wstring& field) { return NoteSafe(field); }

} // namespace

std::wstring FormatBackgroundChanges(const std::vector<BackgroundChange>& changes) {
    std::wstring text;
    for (const auto& c : changes) {
        if (!Clean(c.app) || !Clean(c.name) || !Clean(c.where) || !Clean(c.beforeData) || c.name.empty()) continue;
        text += (c.kind == BackgroundChange::Kind::Service ? L"service|" : L"startup|") + c.app + L"|" + c.name + L"|" + c.where + L"|" +
                std::to_wstring(c.before) + L"|" + c.beforeData + L"|" + (c.wasRunning ? L"1" : L"0") + L";";
    }
    return text;
}

std::vector<BackgroundChange> ParseBackgroundChanges(const std::wstring& text) {
    std::vector<BackgroundChange> changes;
    for (const auto& line : Split(text, L';')) {
        const auto f = Split(line, L'|');
        if (f.size() != 7 || f[2].empty()) continue;
        BackgroundChange c;
        if (f[0] == L"service") c.kind = BackgroundChange::Kind::Service;
        else if (f[0] == L"startup") c.kind = BackgroundChange::Kind::Startup;
        else continue;
        c.app = f[1];
        c.name = f[2];
        c.where = f[3];
        try { c.before = static_cast<unsigned>(std::stoul(f[4])); } catch (...) { continue; }
        c.beforeData = f[5];
        c.wasRunning = f[6] == L"1";
        if (c.kind == BackgroundChange::Kind::Service && (c.before < 2 || c.before > 4)) continue;   // Boot and system drivers are never touched.
        changes.push_back(c);
    }
    return changes;
}

bool StartupApprovedIsOff(const std::vector<unsigned char>& data) {
    return !data.empty() && (data[0] & 1) != 0;   // 3 (and 7, 1) mean off; 2 and 6 on.
}

std::wstring ToHex(const std::vector<unsigned char>& data) {
    static const wchar_t kHex[] = L"0123456789abcdef";
    std::wstring out;
    for (unsigned char b : data) { out += kHex[b >> 4]; out += kHex[b & 15]; }
    return out;
}

std::vector<unsigned char> FromHex(const std::wstring& hex) {
    std::vector<unsigned char> out;
    auto value = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        return -1;
    };
    if (hex.size() % 2) return {};
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = value(hex[i]), lo = value(hex[i + 1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back(static_cast<unsigned char>(hi * 16 + lo));
    }
    return out;
}

} // namespace spikebuster::core
