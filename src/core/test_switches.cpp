#include "core/test_switches.h"

#include <array>

namespace spikebuster::core {

namespace {
constexpr std::array<const wchar_t*, 7> kTabs{L"overview", L"overlay", L"analyzer", L"gsync", L"motion", L"hdr", L"settings"};
constexpr std::array<const wchar_t*, 9> kSections{L"general", L"shortcuts", L"display", L"detection", L"reports",
                                                  L"limiter", L"gpu-power", L"about", L"experimental"};
constexpr int kSettingsTab = 6;

template <size_t N> int IndexOf(const std::array<const wchar_t*, N>& names, const std::wstring& name) {
    for (size_t i = 0; i < N; ++i)
        if (name == names[i]) return static_cast<int>(i);
    return -1;
}
}  // namespace

std::optional<TestOpenTarget> ParseTestOpen(const std::wstring& text) {
    const size_t slash = text.find(L'/');
    TestOpenTarget target;
    target.tab = IndexOf(kTabs, text.substr(0, slash));
    if (target.tab < 0) return std::nullopt;
    if (slash == std::wstring::npos) return target;
    if (target.tab != kSettingsTab) return std::nullopt;
    target.section = IndexOf(kSections, text.substr(slash + 1));
    if (target.section < 0) return std::nullopt;
    return target;
}

std::optional<long long> ParseTestClock(const std::wstring& text) {
    if (text.empty() || text.size() > 12) return std::nullopt;
    long long value = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return std::nullopt;
        value = value * 10 + (c - L'0');
    }
    return value;
}

bool TestBuildsFileAllowed(const std::wstring& name) {
    return name == L"latest.json" || name == L"latest-experimental.json";
}

}  // namespace spikebuster::core
