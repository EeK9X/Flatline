#include "core/feedback.h"


namespace spikebuster::core {

std::string WindowsName(const std::string& version) {
    // The first and third numbers of "major.minor.build[.patch]".
    unsigned parts[3] = {0, 0, 0};
    size_t part = 0;
    bool digits = false;
    for (const char c : version) {
        if (c == '.') { if (!digits || ++part == 3) break; digits = false; continue; }
        if (c < '0' || c > '9' || parts[part] > 100000) { part = 0; break; }
        parts[part] = parts[part] * 10 + static_cast<unsigned>(c - '0');
        digits = true;
    }
    const bool parsed = part >= 2 && digits;
    const char* name = parsed && parts[0] == 10 && parts[2] >= 22000 ? "Windows 11" : parsed && parts[0] == 10 ? "Windows 10" : "Windows";
    return std::string(name) + " (" + version + ")";
}

std::string QueryEncode(const std::string& text) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || byte == '-' ||
            byte == '.' || byte == '_' || byte == '~') {
            out += c;
        } else {
            out += '%';
            out += kHex[byte >> 4];
            out += kHex[byte & 15];
        }
    }
    return out;
}

std::string FeedbackUrl(const std::string& repo, const std::string& version, bool experimental, const std::string& windows) {
    const std::string body = "**What happened, or what would you like?**\n\n\n"
                             "**Steps to see it (for a bug)**\n\n\n"
                             "---\nFlatline " + version + (experimental ? " (Experimental)" : " (Stable)") + "\n" + windows + "\n";
    return "https://github.com/" + repo + "/issues/new?body=" + QueryEncode(body);
}

}  // namespace spikebuster::core
