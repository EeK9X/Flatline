#include "limiter_store.h"
#include "load_cap.h"
#include "sdr_hdr.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cwctype>
#include <istream>
#include <iterator>
#include <ostream>
#include <sstream>
#include <string_view>
#include <vector>

namespace spikebuster::core {
namespace {

std::vector<std::wstring> SplitBars(const std::wstring& line) {
    std::vector<std::wstring> fields;
    std::wstring field;
    for (wchar_t c : line) {
        if (c == L'|') { fields.push_back(field); field.clear(); }
        else if (c != L'\r' && c != L'\n') field += c;
    }
    fields.push_back(field);
    return fields;
}

int ToInt(const std::wstring& text, int fallback, int low, int high) {
    try {
        size_t used = 0;
        const long long value = std::stoll(text, &used);
        if (used != text.size()) return fallback;
        return static_cast<int>(std::clamp<long long>(value, low, high));
    } catch (...) {
        return fallback;
    }
}

// Names never contain '|' or line breaks in practice; drop them if they do.
std::wstring Clean(std::wstring value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](wchar_t c) { return c == L'|' || c == L'\r' || c == L'\n'; }), value.end());
    return value;
}

} // namespace

std::wstring LowerName(std::wstring value) {
    for (auto& c : value) c = static_cast<wchar_t>(std::towlower(c));
    return value;
}

const wchar_t* LimiterModeName(LimiterMode mode) {
    switch (mode) {
    case LimiterMode::Manual: return L"Manual";
    case LimiterMode::Recommended: return L"NVIDIA recommended";
    default: return L"Off";
    }
}

const wchar_t* LimiterEngineName(LimiterEngine engine) {
    switch (engine) {
    case LimiterEngine::Driver: return L"NVIDIA driver";
    case LimiterEngine::Live: return L"Flatline";
    case LimiterEngine::Game: return L"game's own limiter";
    default: return L"default";
    }
}

// A game saved before 2.01. With the anti-cheat override, the features that load into it were
// never asked about, so they go off. Elsewhere, a game that has one on needs no notice.
static void FromBefore201(GameRule& rule) {
    if (rule.antiCheatOverride) rule.AllowLimiterDespiteAntiCheat();
    else rule.loadTold = rule.LoadsFeatures();
}

// A game saved before 2.19. "Off (SDR brightness)" was the default highlights, so where SDR to HDR is off nobody picked it.
static void FromBefore219(GameRule& rule) {
    if (!rule.sdrHdr) rule.sdrHdrHighlights = 1;
}

TargetFit TargetWatch::Classify(double fps, int target) {
    if (fps <= 0 || target <= 0) return TargetFit::Unknown;
    const double slack = std::max(2.0, target * 0.03);
    if (fps > target + slack) return TargetFit::Above;
    if (fps < target - slack) return TargetFit::Below;
    return TargetFit::Holding;
}

TargetFit TargetWatch::Update(double fps, int target, uint64_t nowMs, uint64_t settleMs) {
    const auto now = Classify(fps, target);
    if (now == TargetFit::Unknown) { m_pending = TargetFit::Unknown; return m_fit; }   // Keep the last answer.
    if (now == m_fit) { m_pending = TargetFit::Unknown; return m_fit; }
    if (now != m_pending) { m_pending = now; m_pendingSince = nowMs; }
    // The first answer comes after the settle time too.
    if (nowMs - m_pendingSince >= settleMs) { m_fit = now; m_pending = TargetFit::Unknown; }
    return m_fit;
}

int RecommendedCapFps(double maxRefreshHz) {
    if (maxRefreshHz <= 0) return 0;
    return static_cast<int>(std::floor(maxRefreshHz - maxRefreshHz * maxRefreshHz / 3600.0 + 1e-9));
}

GameRule GameRules::Get(const std::wstring& exe) const {
    const auto it = m_rules.find(LowerName(exe));
    return it == m_rules.end() ? GameRule{} : it->second;
}

void GameRules::Set(const std::wstring& exe, const GameRule& rule) {
    const auto key = LowerName(Clean(exe));
    if (key.empty()) return;
    m_rules[key] = rule;
}

void GameRules::Read(std::wistream& in) {
    m_rules.clear();
    std::wstring line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == L'#') continue;
        const auto f = SplitBars(line);
        if (f.size() < 3 || f[0].empty()) continue;
        GameRule rule;
        rule.mode = static_cast<LimiterMode>(ToInt(f[1], 0, 0, 2));
        rule.manualFps = ToInt(f[2], 0, 0, 1000);
        // Field 4 was v1.2's Auto-Lock cap (ignored); field 5 is the engine (1.5).
        if (f.size() >= 5) rule.engine = static_cast<LimiterEngine>(ToInt(f[4], 0, 0, 3));
        // Field 6: anti-cheat override (1.7).
        if (f.size() >= 6) rule.antiCheatOverride = ToInt(f[5], 0, 0, 1) != 0;
        if (f.size() >= 7) rule.pacing = ToInt(f[6], -1, -1, 2);
        // Fields 8 and 9: motion clarity mode and frame rate (1.24).
        if (f.size() >= 9) { rule.motionMode = ToInt(f[7], 0, 0, 5); rule.motionFps = ToInt(f[8], 0, 0, 1000); }
        // Field 10: the display rate for motion clarity (1.31; 0 or 120).
        if (f.size() >= 10) rule.motionHz = ToInt(f[9], 0, 0, 120) == 120 ? 120 : 0;
        // Fields 11 to 15: HDR fixes (1.42).
        if (f.size() >= 15) {
            rule.hdrFix = ToInt(f[10], 0, 0, 1) != 0;
            rule.hdrBlackFloor = ToInt(f[11], 1, 0, 1) != 0;
            rule.hdrTonemap = ToInt(f[12], 1, 0, 1) != 0;
            rule.hdrPeakNits = ToInt(f[13], 0, 0, 10000);
            rule.hdrBrightness = ToInt(f[14], 100, 50, 200);
        }
        // Fields 16 to 19: SDR to HDR (1.43).
        if (f.size() >= 19) {
            rule.sdrHdr = ToInt(f[15], 0, 0, 1) != 0;
            rule.sdrHdrPeakNits = ToInt(f[16], 0, 0, 10000);
            rule.sdrHdrLimit = ToInt(f[17], 1, 0, 1) != 0;
            rule.sdrHdrSrgb = ToInt(f[18], 0, 0, 1) != 0;
        }
        // Field 20: the game's own HDR peak for the highlight fit (1.50; 0 = none).
        if (f.size() >= 20) rule.hdrGamePeakNits = ToInt(f[19], 0, -1, 10000);
        // Field 21: SDR to HDR highlights (1.51). Before it, SDR to HDR always added highlights.
        if (f.size() >= 21) rule.sdrHdrHighlights = ToInt(f[20], 1, 0, 2);
        // Field 22: join the game as it starts (1.81).
        if (f.size() >= 22) rule.joinAtStart = ToInt(f[21], 0, 0, 1) != 0;
        // Fields 23 and 24: the load-based cap (1.90).
        if (f.size() >= 24) {
            rule.loadCap = ToInt(f[22], 0, 0, 1) != 0;
            rule.loadCapLow = ToInt(f[23], kLoadCapDefaultLowFps, kLoadCapMinFps, kLoadCapMaxFps);
        }
        // Field 25: told that the features load into the game (2.01).
        if (f.size() >= 25) rule.loadTold = ToInt(f[24], 0, 0, 1) != 0;
        else FromBefore201(rule);
        // Field 26: SDR to HDR colors (2.19).
        if (f.size() >= 26) rule.sdrHdrColors = ToInt(f[25], kSdrHdrColorsDefault, kSdrHdrColorsDefault, kSdrHdrColorsMax);
        else FromBefore219(rule);
        // Field 27: hide tearing (2.24).
        if (f.size() >= 27) rule.hideTearing = ToInt(f[26], 0, 0, 1) != 0;
        // Fields 28 to 31: the Motion tab's list (2.25).
        if (f.size() >= 30) { rule.motionKept = ToInt(f[27], 0, 0, 5); rule.motionAdded = ToInt(f[28], 0, 0, INT_MAX); rule.lastPlayed = ToInt(f[29], 0, 0, INT_MAX); }
        if (f.size() >= 31) rule.name = f[30];
        m_rules[LowerName(f[0])] = rule;
    }
}

void GameRules::Write(std::wostream& out) const {
    out << L"# Flatline limiter rules: exe|mode (0 off, 1 manual, 2 NVIDIA recommended)|manual fps|unused|engine (0 default, 1 driver, 2 Flatline, 3 game's own)|anti-cheat override (1: in-game limiter allowed)|pacing|motion clarity (0 off, 1 black frames, 2 CRT Beam, 3 Pulsar-style, 4 steady motion, 5 the display's own strobing)|motion fps (0 auto)|motion display Hz (0 as is, 120)|HDR fix|black floor|tonemap|peak nits (0 display)|brightness %|SDR to HDR|SDR to HDR peak nits (0 default)|bright-scene limit|sRGB curve|game's HDR peak nits (0 none, -1 display)|SDR to HDR highlights (0 off, 1 normal, 2 bright colors)|join at start (1: another tool wraps the game's swap chains)|lower the cap in heavy scenes|lowest cap|told that features load into the game|SDR to HDR colors %|hide tearing|motion clarity when it was last on|first on (minutes since 1970)|last played|name\n";
    for (const auto& [exe, rule] : m_rules)
        out << exe << L'|' << static_cast<int>(rule.mode) << L'|' << rule.manualFps << L"|0|" << static_cast<int>(rule.engine) << L'|' << (rule.antiCheatOverride ? 1 : 0) << L'|' << rule.pacing << L'|' << rule.motionMode << L'|' << rule.motionFps << L'|' << rule.motionHz
            << L'|' << (rule.hdrFix ? 1 : 0) << L'|' << (rule.hdrBlackFloor ? 1 : 0) << L'|' << (rule.hdrTonemap ? 1 : 0) << L'|' << rule.hdrPeakNits << L'|' << rule.hdrBrightness
            << L'|' << (rule.sdrHdr ? 1 : 0) << L'|' << rule.sdrHdrPeakNits << L'|' << (rule.sdrHdrLimit ? 1 : 0) << L'|' << (rule.sdrHdrSrgb ? 1 : 0) << L'|' << rule.hdrGamePeakNits << L'|' << rule.sdrHdrHighlights << L'|' << (rule.joinAtStart ? 1 : 0)
            << L'|' << (rule.loadCap ? 1 : 0) << L'|' << rule.loadCapLow << L'|' << (rule.loadTold ? 1 : 0) << L'|' << rule.sdrHdrColors << L'|' << (rule.hideTearing ? 1 : 0)
            << L'|' << rule.motionKept << L'|' << rule.motionAdded << L'|' << rule.lastPlayed << L'|' << Clean(rule.name) << L'\n';
}

bool DriverBackup::Has(const std::wstring& exe) const { return m_entries.count(LowerName(exe)) != 0; }

DriverBackupEntry DriverBackup::Get(const std::wstring& exe) const {
    const auto it = m_entries.find(LowerName(exe));
    return it == m_entries.end() ? DriverBackupEntry{} : it->second;
}

void DriverBackup::Set(const std::wstring& exe, const DriverBackupEntry& entry) {
    const auto key = LowerName(Clean(exe));
    if (key.empty()) return;
    auto copy = entry;
    copy.profileName = Clean(copy.profileName);
    m_entries[key] = copy;
}

void DriverBackup::Remove(const std::wstring& exe) { m_entries.erase(LowerName(exe)); }

bool DriverBackup::Outdated(const std::wstring& exe, const std::wstring& currentProfile) const {
    const auto entry = Get(exe);
    return entry.createdProfile && !currentProfile.empty() && entry.profileName != Clean(currentProfile);
}

DriverCapStep StepForDriverCap(bool limiterCanRun, bool limiterRuns, bool gameRunning, bool neverRuns) {
    if (!limiterCanRun) return DriverCapStep::Hold;
    if (!gameRunning) return neverRuns ? DriverCapStep::Hold : DriverCapStep::Remove;
    return limiterRuns ? DriverCapStep::Remove : DriverCapStep::Leave;
}

uint32_t PowerCloseTarget(uint32_t measured, uint32_t limited, bool pickedByHand) {
    return measured ? measured : pickedByHand ? 0 : limited;
}

void DriverBackup::Read(std::wistream& in) {
    m_entries.clear();
    std::wstring line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == L'#') continue;
        const auto f = SplitBars(line);
        if (f.size() < 6 || f[0].empty()) continue;
        DriverBackupEntry e;
        e.profileName = f[1];
        e.createdProfile = ToInt(f[2], 0, 0, 1) != 0;
        e.hadValue = ToInt(f[3], 0, 0, 1) != 0;
        try { e.value = static_cast<uint32_t>(std::stoul(f[4])); } catch (...) { e.value = 0; }
        e.predefined = ToInt(f[5], 0, 0, 1) != 0;
        m_entries[LowerName(f[0])] = e;
    }
}

void DriverBackup::Write(std::wostream& out) const {
    out << L"# NVIDIA profile values SpikeBuster changed: exe|profile|created profile|had value|value|predefined\n";
    for (const auto& [exe, e] : m_entries)
        out << exe << L'|' << e.profileName << L'|' << (e.createdProfile ? 1 : 0) << L'|' << (e.hadValue ? 1 : 0) << L'|'
            << e.value << L'|' << (e.predefined ? 1 : 0) << L'\n';
}

// GameRule::motionMode in a game's profile.
static constexpr const wchar_t* kMotionKeys[]{L"off", L"black-frames", L"crt-beam", L"pulsar", L"steady-motion", L"display-strobing"};
static int MotionKey(const std::wstring& key) {
    for (int i = 0; i < static_cast<int>(std::size(kMotionKeys)); ++i) if (key == kMotionKeys[i]) return i;
    return 0;
}

std::wstring WriteAppProfile(const std::wstring& exe, const GameRule& rule) {
    std::wostringstream out;
    out << L"# Flatline profile for " << Clean(exe) << L". Edited by Flatline; changes here apply on its next start.\n";
    out << L"exe=" << Clean(exe) << L"\n";
    out << L"mode=" << (rule.mode == LimiterMode::Manual ? L"manual" : rule.mode == LimiterMode::Recommended ? L"nvidia" : L"off") << L"\n";
    out << L"fps=" << rule.manualFps << L"\n";
    out << L"method=" << (rule.engine == LimiterEngine::Driver ? L"driver" : rule.engine == LimiterEngine::Live ? L"in-game" : rule.engine == LimiterEngine::Game ? L"game" : L"default") << L"\n";
    out << L"pacing=" << (rule.pacing == 0 ? L"smooth" : rule.pacing == 1 ? L"low-latency" : rule.pacing == 2 ? L"nvidia" : L"default") << L"\n";
    out << L"anticheat-override=" << (rule.antiCheatOverride ? 1 : 0) << L"\n";
    out << L"motion=" << kMotionKeys[rule.motionMode] << L"\n";
    out << L"motion-fps=" << rule.motionFps << L"\n";
    out << L"motion-hz=" << rule.motionHz << L"\n";
    out << L"motion-kept=" << kMotionKeys[rule.motionKept] << L"\n";
    out << L"motion-added=" << rule.motionAdded << L"\n";
    out << L"last-played=" << rule.lastPlayed << L"\n";
    if (!rule.name.empty()) out << L"name=" << Clean(rule.name) << L"\n";
    out << L"hdr-fix=" << (rule.hdrFix ? 1 : 0) << L"\n";
    out << L"hdr-black-floor=" << (rule.hdrBlackFloor ? 1 : 0) << L"\n";
    out << L"hdr-tonemap=" << (rule.hdrTonemap ? 1 : 0) << L"\n";
    out << L"hdr-peak=" << rule.hdrPeakNits << L"\n";
    out << L"hdr-brightness=" << rule.hdrBrightness << L"\n";
    out << L"hdr-game-peak=" << rule.hdrGamePeakNits << L"\n";
    out << L"sdr-hdr=" << (rule.sdrHdr ? 1 : 0) << L"\n";
    out << L"sdr-hdr-peak=" << rule.sdrHdrPeakNits << L"\n";
    out << L"sdr-hdr-limit=" << (rule.sdrHdrLimit ? 1 : 0) << L"\n";
    out << L"sdr-hdr-srgb=" << (rule.sdrHdrSrgb ? 1 : 0) << L"\n";
    out << L"sdr-hdr-highlights=" << (rule.sdrHdrHighlights == 2 ? L"bright-colors" : rule.sdrHdrHighlights == 1 ? L"normal" : L"off") << L"\n";
    out << L"join-at-start=" << (rule.joinAtStart ? 1 : 0) << L"\n";
    out << L"load-cap=" << (rule.loadCap ? 1 : 0) << L"\n";
    out << L"load-cap-low=" << rule.loadCapLow << L"\n";
    out << L"hide-tearing=" << (rule.hideTearing ? 1 : 0) << L"\n";
    out << L"sdr-hdr-colors=" << rule.sdrHdrColors << L"\n";
    out << L"load-told=" << (rule.loadTold ? 1 : 0) << L"\n";
    return out.str();
}

bool ReadAppProfile(const std::wstring& text, std::wstring& exe, GameRule& rule) {
    exe.clear();
    rule = GameRule{};
    bool highlightsSeen = false, colorsSeen = false, loadToldSeen = false;
    std::wistringstream in(text);
    std::wstring line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (line.empty() || line[0] == L'#') continue;
        const auto eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        const auto key = LowerName(line.substr(0, eq));
        const auto value = line.substr(eq + 1);
        const auto lower = LowerName(value);
        if (key == L"exe") exe = Clean(value);
        else if (key == L"mode") rule.mode = lower == L"manual" ? LimiterMode::Manual : lower == L"nvidia" ? LimiterMode::Recommended : LimiterMode::Off;
        else if (key == L"fps") rule.manualFps = ToInt(value, 0, 0, 1000);
        else if (key == L"method") rule.engine = lower == L"driver" ? LimiterEngine::Driver : lower == L"in-game" || lower == L"flatline" ? LimiterEngine::Live : lower == L"game" ? LimiterEngine::Game : LimiterEngine::Default;
        else if (key == L"pacing") rule.pacing = lower == L"smooth" ? 0 : lower == L"low-latency" ? 1 : lower == L"nvidia" ? 2 : -1;
        else if (key == L"anticheat-override") rule.antiCheatOverride = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"motion") rule.motionMode = MotionKey(lower);
        else if (key == L"motion-kept") rule.motionKept = MotionKey(lower);
        else if (key == L"motion-added") rule.motionAdded = ToInt(value, 0, 0, INT_MAX);
        else if (key == L"name") rule.name = Clean(value);
        else if (key == L"last-played") rule.lastPlayed = ToInt(value, 0, 0, INT_MAX);
        else if (key == L"motion-fps") rule.motionFps = ToInt(value, 0, 0, 1000);
        else if (key == L"motion-hz") rule.motionHz = ToInt(value, 0, 0, 120) == 120 ? 120 : 0;
        else if (key == L"hdr-fix") rule.hdrFix = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"hdr-black-floor") rule.hdrBlackFloor = ToInt(value, 1, 0, 1) != 0;
        else if (key == L"hdr-tonemap") rule.hdrTonemap = ToInt(value, 1, 0, 1) != 0;
        else if (key == L"hdr-peak") rule.hdrPeakNits = ToInt(value, 0, 0, 10000);
        else if (key == L"hdr-brightness") rule.hdrBrightness = ToInt(value, 100, 50, 200);
        else if (key == L"hdr-game-peak") rule.hdrGamePeakNits = ToInt(value, 0, -1, 10000);
        else if (key == L"sdr-hdr") rule.sdrHdr = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"sdr-hdr-peak") rule.sdrHdrPeakNits = ToInt(value, 0, 0, 10000);
        else if (key == L"sdr-hdr-limit") rule.sdrHdrLimit = ToInt(value, 1, 0, 1) != 0;
        else if (key == L"sdr-hdr-srgb") rule.sdrHdrSrgb = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"sdr-hdr-highlights") { rule.sdrHdrHighlights = lower == L"bright-colors" ? 2 : lower == L"normal" ? 1 : 0; highlightsSeen = true; }
        else if (key == L"join-at-start") rule.joinAtStart = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"load-cap") rule.loadCap = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"load-cap-low") rule.loadCapLow = ToInt(value, kLoadCapDefaultLowFps, kLoadCapMinFps, kLoadCapMaxFps);
        else if (key == L"hide-tearing") rule.hideTearing = ToInt(value, 0, 0, 1) != 0;
        else if (key == L"sdr-hdr-colors") { rule.sdrHdrColors = ToInt(value, kSdrHdrColorsDefault, kSdrHdrColorsDefault, kSdrHdrColorsMax); colorsSeen = true; }
        else if (key == L"load-told") { rule.loadTold = ToInt(value, 0, 0, 1) != 0; loadToldSeen = true; }
    }
    if (!loadToldSeen) FromBefore201(rule);
    if (!highlightsSeen) rule.sdrHdrHighlights = 1;   // A profile from before 1.51.
    if (!colorsSeen) FromBefore219(rule);
    return !exe.empty();
}

std::wstring AppProfileFileName(const std::wstring& exe) {
    std::wstring name = LowerName(Clean(exe));
    for (auto& c : name) if (c < 32 || std::wstring_view(L"<>:\"/\\|?*").find(c) != std::wstring_view::npos) c = L'_';
    return name + L".ini";
}

} // namespace spikebuster::core
