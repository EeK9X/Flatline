// Shared by the programs that give the C++ version's answers: one request a line on stdin, one answer a line on stdout.
// A line is an operation and its arguments, separated by tabs; \n, \r, \t and \\ are escaped. Build with build.sh.
#pragma once

#include <cstdint>
#include <cwchar>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <type_traits>
#include <vector>

using Args = std::vector<std::wstring>;
using Ops = std::map<std::string, std::function<std::wstring(const Args&)>>;

// UTF-8 both ways (wchar_t holds a whole code point here).
inline std::wstring Wide(const std::string& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int more = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        uint32_t cp = more == 0 ? c : more == 1 ? c & 0x1F : more == 2 ? c & 0x0F : c & 0x07;
        for (int k = 1; k <= more; ++k) cp = cp << 6 | (static_cast<unsigned char>(s[i + static_cast<size_t>(k)]) & 0x3F);
        out += static_cast<wchar_t>(cp);
        i += static_cast<size_t>(more) + 1;
    }
    return out;
}
inline std::string Narrow(const std::wstring& s) {
    std::string out;
    for (const wchar_t w : s) {
        const auto c = static_cast<uint32_t>(w);
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) { out += static_cast<char>(0xC0 | c >> 6); out += static_cast<char>(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += static_cast<char>(0xE0 | c >> 12); out += static_cast<char>(0x80 | (c >> 6 & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
        else { out += static_cast<char>(0xF0 | c >> 18); out += static_cast<char>(0x80 | (c >> 12 & 0x3F)); out += static_cast<char>(0x80 | (c >> 6 & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    }
    return out;
}

inline int I(const std::wstring& s) { return std::stoi(s); }
inline double D(const std::wstring& s) { return std::stod(s); }
// Lists travel with "\x1f" between items; an empty argument is an empty list.
inline Args L(const std::wstring& s) {
    Args out;
    if (s.empty()) return out;
    std::wstring item;
    for (wchar_t c : s) if (c == 0x1F) { out.push_back(item); item.clear(); } else item += c;
    out.push_back(item);
    return out;
}
struct Out {
    std::wstring text;
    template <class T> Out& operator<<(const T& v) {
        if (!text.empty()) text += L' ';
        if constexpr (std::is_same_v<T, bool>) text += v ? L"1" : L"0";
        else if constexpr (std::is_enum_v<T>) text += std::to_wstring(static_cast<int>(v));
        else if constexpr (std::is_floating_point_v<T>) { wchar_t b[64]; std::swprintf(b, 64, L"%.6f", static_cast<double>(v)); text += b; }
        else if constexpr (std::is_arithmetic_v<T>) text += std::to_wstring(v);
        else { text += L"["; text += v; text += L"]"; }
        return *this;
    }
};

inline int Answer(const Ops& ops) {
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::vector<std::string> parts(1);
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '\t') parts.emplace_back();
            else if (line[i] == '\\') { const char c = line[++i]; parts.back() += c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c; }
            else parts.back() += line[i];
        }
        Args args;
        for (size_t i = 1; i < parts.size(); ++i) args.push_back(Wide(parts[i]));
        const auto op = ops.find(parts[0]);
        std::string out;
        for (char c : op == ops.end() ? "unknown operation" : Narrow(op->second(args)))
            out += c == '\n' ? std::string("\\n") : c == '\r' ? std::string("\\r") : c == '\t' ? std::string("\\t") : c == '\\' ? std::string("\\\\") : std::string(1, c);
        std::cout << out << '\n';
    }
    return 0;
}
