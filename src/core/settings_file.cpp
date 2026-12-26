#include "core/settings_file.h"

#include "core/text.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace spikebuster::core {
namespace {

namespace fs = std::filesystem;

std::FILE* OpenForWriting(const fs::path& path) {
#ifdef _WIN32
    std::FILE* file = nullptr;
    return _wfopen_s(&file, path.c_str(), L"wb") == 0 ? file : nullptr;
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

bool OnDisk(std::FILE* file) {
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

// One line of UTF-8; false when it isn't.
bool FromUtf8(const std::string& line, std::wstring& out) {
    out.clear();
    for (size_t i = 0; i < line.size();) {
        const auto first = static_cast<unsigned char>(line[i++]);
        const int more = first < 0x80 ? 0 : first >= 0xC2 && first < 0xE0 ? 1 : (first & 0xF0) == 0xE0 ? 2 : first >= 0xF0 && first < 0xF5 ? 3 : -1;
        if (more < 0 || line.size() - i < static_cast<size_t>(more)) return false;
        uint32_t code = more == 0 ? first : first & (0x3Fu >> more);
        for (int k = 0; k < more; ++k) {
            const auto next = static_cast<unsigned char>(line[i++]);
            if ((next & 0xC0) != 0x80) return false;
            code = code << 6 | (next & 0x3Fu);
        }
        if ((more == 2 && (code < 0x800 || (code >= 0xD800 && code < 0xE000))) || (more == 3 && (code < 0x10000 || code > 0x10FFFF))) return false;
        if constexpr (sizeof(wchar_t) == 2) {
            if (code >= 0x10000) {
                out += static_cast<wchar_t>(0xD800 + ((code - 0x10000) >> 10));
                code = 0xDC00 + ((code - 0x10000) & 0x3FF);
            }
        }
        out += static_cast<wchar_t>(code);
    }
    return true;
}

} // namespace

bool WriteWholeFile(const fs::path& path, const std::string& bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path temp = path;
    temp += L".tmp";
    std::FILE* file = OpenForWriting(temp);
    if (!file) return false;
    bool ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size() && std::fflush(file) == 0 && OnDisk(file);
    ok = std::fclose(file) == 0 && ok;
    if (ok) {
        fs::rename(temp, path, ec);
        ok = !ec;
    }
    if (!ok) fs::remove(temp, ec);
    return ok;
}

bool HasContent(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::error_code ec;
    if (!in.is_open()) return fs::exists(file, ec);
    for (char c; in.get(c);) {
        if (c == '\0') return false;
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return true;
    }
    return false;
}

std::string SettingsBytes(const std::wstring& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t code = static_cast<uint32_t>(text[i]);
        if (code >= 0xD800 && code < 0xDC00 && i + 1 < text.size() && static_cast<uint32_t>(text[i + 1]) >= 0xDC00 && static_cast<uint32_t>(text[i + 1]) < 0xE000)
            code = 0x10000 + ((code - 0xD800) << 10) + (static_cast<uint32_t>(text[++i]) - 0xDC00);
        else if ((code >= 0xD800 && code < 0xE000) || code > 0x10FFFF) code = 0xFFFD;   // Half a letter.
        if (code < 0x80) { out += static_cast<char>(code); continue; }
        const int more = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
        out += static_cast<char>((more == 1 ? 0xC0u : more == 2 ? 0xE0u : 0xF0u) | code >> (6 * more));
        for (int k = more - 1; k >= 0; --k) out += static_cast<char>(0x80 | (code >> (6 * k) & 0x3F));
    }
    return out;
}

std::wstring SettingsText(const std::string& bytes) {
    std::wstring text, part;
    for (size_t start = 0; start < bytes.size();) {
        const size_t newline = bytes.find('\n', start), end = newline == std::string::npos ? bytes.size() : newline + 1;
        const std::string line = bytes.substr(start, end - start);
        start = end;
        if (FromUtf8(line, part)) text += part;
        else for (const char c : line) text += static_cast<wchar_t>(static_cast<unsigned char>(c));
    }
    return text;
}

std::wstring OneLineList(const std::wstring& list) {
    std::wstring line, item;
    const auto add = [&] {
        item = Trim(item);
        if (!item.empty()) line += (line.empty() ? L"" : L", ") + item;
        item.clear();
    };
    for (const wchar_t c : list) {
        if (c == L',' || c == L';' || c == L'\r' || c == L'\n') add();
        else item += c;
    }
    add();
    return line;
}

std::wstring RejoinLists(const std::wstring& ini) {
    std::wstring out;
    bool inList = false;
    for (size_t start = 0; start < ini.size();) {
        const size_t newline = ini.find(L'\n', start), end = newline == std::wstring::npos ? ini.size() : newline;
        const std::wstring line = Trim(ini.substr(start, end - start));
        start = end + 1;
        const size_t equals = line.find(L'=');
        if (equals == std::wstring::npos && inList) {
            if (!line.empty()) out.insert(out.size() - 1, L", " + line);   // Before the list's line break.
            continue;
        }
        const std::wstring key = equals == std::wstring::npos ? std::wstring() : Lower(Trim(line.substr(0, equals)));
        inList = key == L"exclusions" || key == L"alwaysgames";
        out += line + L"\n";
    }
    return out;
}

} // namespace spikebuster::core
