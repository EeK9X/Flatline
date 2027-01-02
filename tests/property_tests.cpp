// Property tests: the same rule checked on thousands of generated inputs (fixed
// seed, so a failure repeats; FLATLINE_TEST_SEED=<n> tries another, and a failed
// run prints its seed). They guard the pure logic that past bugs touched:
// version order for updates, settings files that must read back what was saved,
// and the NVIDIA recommended cap.
#include "check.h"

#include "core/limiter_store.h"
#include "core/update.h"

#include <random>
#include <sstream>
#include <string>

using namespace spikebuster::core;

namespace {

std::mt19937& Rng() {
    static std::mt19937 rng(sbtest::Seed());
    return rng;
}
int Pick(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(Rng()); }

std::string RandomVersion() {
    return std::to_string(Pick(0, 3)) + "." + std::to_string(Pick(0, 60)) + "." + std::to_string(Pick(0, 300));
}

int Sign(int v) { return (v > 0) - (v < 0); }

std::string JsonString(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out + "\"";
}

GameRule RandomRule() {
    GameRule r;
    r.mode = static_cast<LimiterMode>(Pick(0, 2));
    r.manualFps = Pick(0, 1000);
    r.engine = static_cast<LimiterEngine>(Pick(0, 3));
    r.antiCheatOverride = Pick(0, 1) != 0;
    r.loadTold = Pick(0, 1) != 0;
    r.pacing = Pick(-1, 2);
    r.motionMode = Pick(0, 4);
    r.motionKept = Pick(0, 5);
    r.motionAdded = Pick(0, 40000000);
    r.lastPlayed = Pick(0, 40000000);
    r.name = Pick(0, 1) ? L"Game.exe" : L"";
    r.motionFps = Pick(0, 1000);
    r.motionHz = Pick(0, 1) ? 120 : 0;
    r.hdrFix = Pick(0, 1) != 0;
    r.hdrBlackFloor = Pick(0, 1) != 0;
    r.hdrTonemap = Pick(0, 1) != 0;
    r.hdrPeakNits = Pick(0, 10000);
    r.hdrBrightness = Pick(50, 200);
    r.hdrGamePeakNits = Pick(-1, 10000);
    r.sdrHdr = Pick(0, 1) != 0;
    r.sdrHdrPeakNits = Pick(0, 10000);
    r.sdrHdrLimit = Pick(0, 1) != 0;
    r.sdrHdrSrgb = Pick(0, 1) != 0;
    r.sdrHdrHighlights = Pick(0, 2);
    r.sdrHdrColors = Pick(100, 200);
    r.loadCap = Pick(0, 1) != 0;
    r.loadCapLow = Pick(30, 240);
    r.hideTearing = Pick(0, 1) != 0;
    return r;
}

bool SameRule(const GameRule& a, const GameRule& b) {
    return a.mode == b.mode && a.manualFps == b.manualFps && a.engine == b.engine &&
           a.antiCheatOverride == b.antiCheatOverride && a.pacing == b.pacing && a.motionMode == b.motionMode &&
           a.motionFps == b.motionFps && a.motionHz == b.motionHz && a.hdrFix == b.hdrFix &&
           a.hdrBlackFloor == b.hdrBlackFloor && a.hdrTonemap == b.hdrTonemap && a.hdrPeakNits == b.hdrPeakNits &&
           a.hdrBrightness == b.hdrBrightness && a.hdrGamePeakNits == b.hdrGamePeakNits && a.sdrHdr == b.sdrHdr &&
           a.sdrHdrPeakNits == b.sdrHdrPeakNits && a.sdrHdrLimit == b.sdrHdrLimit && a.sdrHdrSrgb == b.sdrHdrSrgb &&
           a.sdrHdrHighlights == b.sdrHdrHighlights && a.loadCap == b.loadCap && a.loadCapLow == b.loadCapLow && a.loadTold == b.loadTold &&
           a.sdrHdrColors == b.sdrHdrColors && a.hideTearing == b.hideTearing &&
           a.motionKept == b.motionKept && a.motionAdded == b.motionAdded && a.lastPlayed == b.lastPlayed && a.name == b.name;
}

bool InRange(const GameRule& r) {
    return static_cast<int>(r.mode) >= 0 && static_cast<int>(r.mode) <= 2 && r.manualFps >= 0 && r.manualFps <= 1000 &&
           static_cast<int>(r.engine) >= 0 && static_cast<int>(r.engine) <= 3 && r.pacing >= -1 && r.pacing <= 2 &&
           r.motionMode >= 0 && r.motionMode <= 5 && r.motionKept >= 0 && r.motionKept <= 5 && r.motionAdded >= 0 && r.lastPlayed >= 0 && r.motionFps >= 0 && r.motionFps <= 1000 &&
           (r.motionHz == 0 || r.motionHz == 120) && r.hdrPeakNits >= 0 && r.hdrPeakNits <= 10000 &&
           r.hdrBrightness >= 50 && r.hdrBrightness <= 200 && r.hdrGamePeakNits >= -1 && r.hdrGamePeakNits <= 10000 &&
           r.sdrHdrPeakNits >= 0 && r.sdrHdrPeakNits <= 10000 && r.sdrHdrHighlights >= 0 && r.sdrHdrHighlights <= 2 &&
           r.loadCapLow >= 30 && r.loadCapLow <= 240 && r.sdrHdrColors >= 100 && r.sdrHdrColors <= 200;
}

} // namespace

TEST(PropertyVersionOrderIsATotalOrder) {
    for (int i = 0; i < 3000; ++i) {
        const auto a = RandomVersion(), b = RandomVersion(), c = RandomVersion();
        CHECK_EQ(CompareVersions(a, a), 0);
        CHECK_EQ(Sign(CompareVersions(a, b)), -Sign(CompareVersions(b, a)));
        if (CompareVersions(a, b) <= 0 && CompareVersions(b, c) <= 0) CHECK(CompareVersions(a, c) <= 0);
        CHECK_EQ(CompareVersions("v" + a, a), 0);
        // Same order as comparing the numbers part by part (1.9 is older than 1.10).
        const auto pa = ParseVersion(a), pb = ParseVersion(b);
        CHECK(pa.has_value() && pb.has_value());
        CHECK_EQ(Sign(CompareVersions(a, b)), (*pa > *pb) - (*pa < *pb));
    }
}

TEST(PropertyStableUpdateOffersExactlyNewerVersions) {
    for (int i = 0; i < 2000; ++i) {
        const auto current = RandomVersion(), latest = RandomVersion();
        UpdateInfo info{latest, "", "Flatline-" + latest + "-portable.zip", ""};
        const auto offer = DecideUpdate(current, false, UpdateChannel::Stable, info);
        CHECK((offer == UpdateOffer::Newer) == (CompareVersions(latest, current) > 0));
        CHECK(offer == UpdateOffer::Newer || offer == UpdateOffer::None);
    }
}

TEST(PropertyLatestJsonReadsBackWhatWasWritten) {
    const std::string chars = "abcXYZ 019.-\"\\\n\xC3\xA9";
    for (int i = 0; i < 1000; ++i) {
        const auto version = RandomVersion();
        std::string notes;
        for (int n = Pick(0, 40); n > 0; --n) notes += chars[Pick(0, static_cast<int>(chars.size()) - 1)];
        std::string sha;
        if (Pick(0, 1)) for (int n = 0; n < 64; ++n) sha += "0123456789abcdef"[Pick(0, 15)];
        const auto zip = "Flatline-" + version + "-portable.zip";
        const auto json = "{\"version\":" + JsonString(version) + ",\"notes\":" + JsonString(notes) +
                          ",\"zip\":" + JsonString(zip) + ",\"sha256\":" + JsonString(sha) + "}";
        const auto info = ParseLatestJson(json);
        CHECK(info.has_value());
        if (!info) continue;
        CHECK_EQ(info->version, version);
        CHECK_EQ(info->notes, notes);
        CHECK_EQ(info->zip, zip);
        CHECK_EQ(info->sha256, sha);
    }
}

TEST(PropertyRecommendedCapStaysBelowRefreshAndRisesWithIt) {
    int last = 0;
    for (int hz = 1; hz <= 1000; ++hz) {
        const int cap = RecommendedCapFps(hz);
        CHECK(cap >= 0 && cap <= hz);
        CHECK(cap >= last);
        last = cap;
    }
}

TEST(PropertyGameRulesReadBackWhatWasSaved) {
    for (int i = 0; i < 500; ++i) {
        GameRules rules;
        std::vector<std::pair<std::wstring, GameRule>> saved;
        for (int n = Pick(1, 5); n > 0; --n) {
            const auto exe = L"game" + std::to_wstring(Pick(0, 9999)) + L".exe";
            const auto rule = RandomRule();
            rules.Set(exe, rule);
            saved.emplace_back(exe, rule);
        }
        std::wstringstream text;
        rules.Write(text);
        GameRules loaded;
        loaded.Read(text);
        CHECK_EQ(loaded.All().size(), rules.All().size());
        for (const auto& [exe, rule] : rules.All()) CHECK(SameRule(loaded.Get(exe), rule));
    }
}

TEST(PropertyAppProfilesReadBackWhatWasSaved) {
    for (int i = 0; i < 500; ++i) {
        const auto rule = RandomRule();
        std::wstring exe;
        GameRule loaded;
        CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, loaded));
        CHECK(exe == L"Game.exe");
        CHECK(SameRule(loaded, rule));
    }
}

TEST(PropertyDamagedRuleFilesStayInRange) {
    // Hand-edited or damaged files: any numbers, any field count. Every value read is in range.
    for (int i = 0; i < 2000; ++i) {
        std::wstring line = L"x.exe";
        for (int n = Pick(0, 24); n > 0; --n) line += L"|" + std::to_wstring(Pick(-100000, 100000));
        std::wstringstream text(line + L"\n");
        GameRules rules;
        rules.Read(text);
        for (const auto& [exe, rule] : rules.All()) CHECK(InRange(rule));
    }
}
