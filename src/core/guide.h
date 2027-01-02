// The Guide link in About and the Learn more links (2.25): docs/GUIDE.md, opened in the browser at the right section.
// tools/lint.sh checks that the guide has every section named here.
#pragma once

#include <array>
#include <string>

namespace spikebuster::core {

enum class Guide { About, Motion, Strobing, Hdr, Count };

inline constexpr std::array<const wchar_t*, static_cast<size_t>(Guide::Count)> kGuideAnchors{
    L"", L"#motion-clarity", L"#displays-that-flash-by-themselves", L"#hdr"};

inline std::wstring GuideUrl(const std::wstring& repo, Guide section) {
    return L"https://github.com/" + repo + L"/blob/main/docs/GUIDE.md" + kGuideAnchors[static_cast<size_t>(section)];
}

} // namespace spikebuster::core
