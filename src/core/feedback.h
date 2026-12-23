// "Send feedback" in Settings > About (1.86): opens a new GitHub issue with the app, its version and the Windows
// version filled in. Flatline sends nothing; the person reads the page and submits it on GitHub, or doesn't.
#pragma once

#include <string>

namespace spikebuster::core {

// "10.0.26100.4652" -> "Windows 11 (10.0.26100.4652)": builds from 22000 on are Windows 11.
std::string WindowsName(const std::string& version);

// Percent-encoding for a URL query value: letters, digits and -._~ stay, everything else is %XX (UTF-8 bytes).
std::string QueryEncode(const std::string& text);

// https://github.com/<repo>/issues/new?body=...: two questions, then "Flatline <version> (<channel>)" and the
// Windows line. No title, labels or anything else (labels need write access, or GitHub answers 404).
std::string FeedbackUrl(const std::string& repo, const std::string& version, bool experimental, const std::string& windows);

}  // namespace spikebuster::core
