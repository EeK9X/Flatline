// Manual update check: the pure parts (latest.json, version order). The app's
// updater (src/app/updater.cpp) does the downloads; nothing here touches the network.
#pragma once

#include <array>
#include <optional>
#include <string>

namespace spikebuster::core {

// The builds branch's latest.json: {"version","notes","zip","sha256"}.
struct UpdateInfo {
    std::string version;   // "1.18.70"
    std::string notes;     // Plain text, \n for new lines.
    std::string zip;       // "Flatline-1.18.70-portable.zip"
    std::string sha256;    // 64 hex digits, or empty (then Install refuses it).
};

// Reads the four fields; nullopt when version or zip is missing or a value is malformed.
std::optional<UpdateInfo> ParseLatestJson(const std::string& json);

// "1.17.65" -> {1, 17, 65}. Missing parts are 0; nullopt when not a version.
std::optional<std::array<int, 3>> ParseVersion(const std::string& text);
// < 0 when a is older than b, 0 equal, > 0 newer. Unparsable versions compare as 0.0.0.
int CompareVersions(const std::string& a, const std::string& b);

// A zip name that is a plain file name for this app: "Flatline-<version>-portable.zip".
bool SafeZipName(const std::string& name);

// Update channels (1.48). Stable is the default; Experimental gets new features
// first (EXPERIMENTAL.md). Each channel has its own file on the builds branch.
enum class UpdateChannel { Stable = 0, Experimental = 1 };
const char* LatestFileName(UpdateChannel channel);   // "latest.json" or "latest-experimental.json"
// "Flatline-1.48.230-experimental-portable.zip": the Experimental build's zip.
bool IsExperimentalZip(const std::string& name);

// What Check for updates offers.
enum class UpdateOffer {
    None,           // Up to date on this channel.
    Newer,          // A newer build of the same kind.
    SwitchChannel,  // The other kind of build: Experimental, or "Go back to Stable" (even when not newer).
    Mismatch,       // The file names a zip of the wrong kind: offer nothing.
};
// `current`: this copy's version; `runningExperimental`: this copy is the Experimental build;
// `channel`: the user's choice; `info`: that channel's latest file.
UpdateOffer DecideUpdate(const std::string& current, bool runningExperimental, UpdateChannel channel, const UpdateInfo& info);

// The update dialog's first line when a Stable build switches to the Experimental channel (1.54.4):
// says it installs the Experimental build, and "of the same version" when the versions match.
std::wstring ToExperimentalText(const std::wstring& installed, const std::wstring& offered);

// 1.70: the Experimental channel has nothing to test when its file is missing, or when its newest
// build is older than Stable's (a leftover from before the last Stable publish). Experimental is
// only published while experimental features exist, and then each publish matches Stable's version.
// `experimental`: the Experimental file, if it exists and could be read; `stable`: latest.json.
bool ExperimentalChannelEmpty(const std::optional<UpdateInfo>& experimental, const UpdateInfo& stable);

// 1.92: just after a publish, the plain address can give the old Experimental file next to the new Stable one, which
// would read as an empty channel and offer to go back to Stable. `limited`: the files came from the plain address.
bool ExperimentalFileMayBeBehind(const std::optional<UpdateInfo>& experimental, const UpdateInfo& stable, bool limited);

// What the update check says when the Experimental channel is empty: the channel gives Stable.
std::wstring NoExperimentalText();

// 1.79: the check when Flatline starts (Settings > About > Check at startup, on by default).
// At most one a day, and nothing between starts: the app waits once after start, then asks once.
constexpr int kAutoCheckDelayMs = 10000;         // The wait after start.
constexpr int kAutoCheckBusyRetryMs = 60000;     // A game is in front: wait a minute and look again.
constexpr long long kAutoCheckIntervalSeconds = 24 * 60 * 60;
// Whether a start-up check is due: on, and never done (`lastCheck` 0 or negative), a day ago, or the
// clock was set back past the last one (it would otherwise wait for years). Unix seconds.
bool AutoCheckDue(bool enabled, long long lastCheck, long long now);
// Whether a start-up check's offer deserves a notice: only a newer build on the user's own channel.
// An offer to switch channel, "up to date" and every error stay silent.
bool AutoNoticeWanted(UpdateOffer offer);
// The button at the bottom of the Overview: gray while Flatline works on it, "Update to X" once a check found X
// (without " Experimental", so it always fits).
enum class UpdateWork { None, Checking, Downloading };
std::wstring UpdateButtonText(UpdateWork work, const std::wstring& found);

// 1.92: where the builds branch's files come from. GitHub's API always gives the newest file but allows 60 requests
// an hour per internet address; the plain address has no such hourly count but can be about 5 minutes behind.
enum class BuildsSource { Api, Plain };
std::wstring BuildsFileUrl(BuildsSource source, const std::wstring& repo, const std::wstring& name);
// GitHub's answers when a limit is reached.
constexpr bool GitHubLimited(unsigned long status) { return status == 403 || status == 429; }
// Asks the API first, and the plain address only when the API says its limit is reached. `limited` remembers that for
// the rest of the same check, because GitHub asks apps not to keep calling the API then. `get(source)` returns a
// response with a `status` (0: no answer). When the plain address gives no answer either, the limit is the reason to show.
template <class Get>
auto GetFromBuilds(Get&& get, bool& limited) {
    if (limited) return get(BuildsSource::Plain);
    auto api = get(BuildsSource::Api);
    if (!GitHubLimited(api.status)) return api;
    limited = true;
    auto plain = get(BuildsSource::Plain);
    return plain.status ? plain : api;
}

// Whether a download may be installed: its SHA-256 is the published one. No published SHA-256 means no (1.92).
bool DownloadVerified(const std::string& published, const std::string& actual);

// Lower-case hex of 32 bytes.
std::string HexDigest(const unsigned char* bytes, size_t size);

} // namespace spikebuster::core
