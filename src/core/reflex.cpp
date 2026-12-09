#include "core/reflex.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <string_view>

namespace spikebuster::core {
namespace {

std::wstring LowerCopy(const std::wstring& text) {
    std::wstring out(text);
    for (auto& ch : out) if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    return out;
}

std::wstring FileOf(const std::wstring& lower) {
    const auto slash = lower.find_last_of(L"\\/");
    return slash == std::wstring::npos ? lower : lower.substr(slash + 1);
}

bool Contains(const uint8_t* data, size_t size, std::string_view needle) {
    if (needle.empty() || size < needle.size()) return false;
    const auto* begin = reinterpret_cast<const char*>(data);
    const std::boyer_moore_horspool_searcher searcher(needle.begin(), needle.end());
    return std::search(begin, begin + size, searcher) != begin + size;
}

} // namespace

const wchar_t* ReflexSignText(ReflexSign sign) {
    switch (sign) {
    case ReflexSign::Markers: return L"Reflex markers from the game";
    case ReflexSign::Streamline: return L"NVIDIA Streamline Reflex";
    case ReflexSign::VulkanLayer: return L"NVIDIA Reflex for Vulkan";
    case ReflexSign::UnityPlugin: return L"NVIDIA Unity plug-in";
    case ReflexSign::FrameGeneration: return L"DLSS Frame Generation (needs Reflex)";
    case ReflexSign::GameFiles: return L"Reflex in the game's files";
    default: return L"";
    }
}

ReflexSign ReflexSignFromModule(const std::wstring& module) {
    const auto file = FileOf(LowerCopy(module));
    if (file == L"sl.reflex.dll" || file == L"sl.pcl.dll") return ReflexSign::Streamline;
    if (file == L"nvlowlatencyvk.dll") return ReflexSign::VulkanLayer;
    if (file == L"nvunityplugin.dll") return ReflexSign::UnityPlugin;
    if (file == L"nvngx_dlssg.dll" || file == L"sl.dlss_g.dll") return ReflexSign::FrameGeneration;
    return ReflexSign::None;
}

ReflexSign ReflexSignFromModules(const std::vector<std::wstring>& modules) {
    for (const auto& module : modules)
        if (const auto sign = ReflexSignFromModule(module); sign != ReflexSign::None) return sign;
    return ReflexSign::None;
}

bool ContainsReflexStats(const uint8_t* data, size_t size) {
    if (!data || !size) return false;
    // The provider ID as stored in memory (GUID: little-endian first three fields).
    static constexpr std::array<char, 16> kProviderId{
        '\x06', '\x6F', '\x21', '\x0D', '\xA6', '\x82', '\x49', '\x4D',
        '\xBC', '\x4F', '\x8F', '\x38', '\xAE', '\x56', '\xEF', '\xAB'};
    if (Contains(data, size, std::string_view(kProviderId.data(), kProviderId.size()))) return true;
    for (const std::string_view name : {std::string_view("PCLStatsEvent"), std::string_view("ReflexStatsEvent"),
                                        std::string_view("PCLStatsTraceLoggingProvider"), std::string_view("ReflexStatsTraceLoggingProvider")})
        if (Contains(data, size, name)) return true;
    return false;
}

std::wstring GameInstallFolder(const std::wstring& exePath) {
    auto lower = LowerCopy(exePath);
    for (auto& ch : lower) if (ch == L'/') ch = L'\\';
    const auto slash = lower.find_last_of(L'\\');
    if (slash == std::wstring::npos) return L"";
    std::wstring folder = lower.substr(0, slash + 1);
    // <game>\<Project>\Binaries\Win64\game.exe (Unreal): the game is two folders up.
    static constexpr std::array<std::wstring_view, 4> kBinaries{L"\\binaries\\win64\\", L"\\binaries\\wingdk\\", L"\\binaries\\win32\\", L"\\bin\\x64\\"};
    for (const auto tail : kBinaries) {
        if (folder.size() > tail.size() && folder.compare(folder.size() - tail.size(), tail.size(), tail) == 0) {
            folder.resize(folder.size() - tail.size() + 1);
            if (tail.rfind(L"\\binaries", 0) == 0) {
                // Up one more, from <Project>\ to <game>\.
                const auto up = folder.find_last_of(L'\\', folder.size() - 2);
                if (up != std::wstring::npos) folder.resize(up + 1);
            }
            break;
        }
    }
    return folder;
}

bool IsGameOwnModule(const std::wstring& module, const std::wstring& gameFolder, const std::wstring& windowsFolder) {
    if (gameFolder.size() < 4) return false;   // "c:\" alone would take in everything.
    auto lower = LowerCopy(module);
    for (auto& ch : lower) if (ch == L'/') ch = L'\\';
    if (!windowsFolder.empty() && lower.rfind(windowsFolder, 0) == 0) return false;
    return lower.rfind(gameFolder, 0) == 0;
}

ReflexSupport ReflexState::Support() const {
    if (markers || moduleSign != ReflexSign::None || fileSign != ReflexSign::None) return ReflexSupport::Yes;
    return filesRead ? ReflexSupport::No : ReflexSupport::Unknown;
}

ReflexSign ReflexState::Sign() const {
    if (markers) return ReflexSign::Markers;
    if (moduleSign != ReflexSign::None) return moduleSign;
    return fileSign;
}

} // namespace spikebuster::core
