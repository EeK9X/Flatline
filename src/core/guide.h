// The Guide links (2.11): the longer explanations are in docs/GUIDE.md, opened in the browser at the right section.
// tools/lint.sh checks that the guide has every section named here.
#pragma once

#include <array>
#include <string>

namespace spikebuster::core {

enum class Guide { Limiter, Gsync, Motion, Hdr, Experimental, Count };

inline constexpr std::array<const wchar_t*, static_cast<size_t>(Guide::Count)> kGuideAnchors{
    L"#limiter", L"#g-sync-and-freesync", L"#motion-clarity", L"#hdr", L"#experimental-features"};

inline std::wstring GuideUrl(const std::wstring& repo, Guide section) {
    return L"https://github.com/" + repo + L"/blob/main/docs/GUIDE.md" + kGuideAnchors[static_cast<size_t>(section)];
}

} // namespace spikebuster::core
