#include "linux/profile.h"

#include <filesystem>
#include <fstream>
#include <iterator>

namespace flatline::linux_app {

namespace core = spikebuster::core;
namespace fs = std::filesystem;

std::wstring Widen(const std::string& utf8) {
    std::wstring out;
    for (size_t i = 0; i < utf8.size();) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        const size_t length = lead < 0x80 ? 1 : (lead >> 5) == 6 ? 2 : (lead >> 4) == 14 ? 3 : (lead >> 3) == 30 ? 4 : 0;
        char32_t c = length == 1 ? lead : length ? lead & (0x7Fu >> length) : 0;
        bool good = length > 0 && i + length <= utf8.size();
        for (size_t k = 1; good && k < length; ++k) {
            const auto next = static_cast<unsigned char>(utf8[i + k]);
            good = (next & 0xC0) == 0x80;
            c = (c << 6) | (next & 0x3F);
        }
        out += good ? static_cast<wchar_t>(c) : L'\uFFFD';
        i += good ? length : 1;
    }
    return out;
}

std::string Narrow(const std::wstring& text) {
    std::string out;
    for (const wchar_t w : text) {
        const auto c = static_cast<char32_t>(w);
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::string ProfilePath(const std::string& dataFolder, const std::string& gameName) {
    // Lower case, as the Windows app compares names without case.
    return dataFolder + "/Profiles/Apps/" + Narrow(core::AppProfileFileName(core::LowerName(Widen(gameName))));
}

bool LoadProfile(const std::string& path, core::GameRule& rule) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    std::wstring exe;
    return core::ReadAppProfile(Widen(text), exe, rule);
}

bool SaveProfile(const std::string& path, const std::string& gameName, const core::GameRule& rule) {
    // Written beside the old one and swapped in, so a running game never reads half a file.
    std::error_code error;
    fs::create_directories(fs::path(path).parent_path(), error);
    const std::string fresh = path + ".new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << Narrow(core::WriteAppProfile(Widen(gameName), rule));
        if (!out.flush()) return false;
    }
    fs::rename(fresh, path, error);
    return !error;
}

} // namespace flatline::linux_app
