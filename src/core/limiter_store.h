// SpikeBuster core: per-game limiter rules and the driver-setting backup.
//
// Both are small text files in %LOCALAPPDATA%\SpikeBuster:
//   limiter.ini       one line per game:  exe|mode|manualFps|0|engine|antiCheatOverride
//   driver-backup.ini one line per game whose NVIDIA profile SpikeBuster changed:
//                     exe|profile|createdProfile|hadValue|value|predefined
// The backup is written before the driver is touched, so a crash can always be
// undone on the next start.
//
// No Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>

namespace spikebuster::core {

// Off: SpikeBuster leaves the driver alone. Manual: the user's number.
// Recommended: NVIDIA's Reflex guideline from the display's maximum refresh rate.
// (Value 2 was Auto-Lock in v1.2; Auto-Lock is parked, so those games get Recommended.)
enum class LimiterMode { Off = 0, Manual = 1, Recommended = 2 };
const wchar_t* LimiterModeName(LimiterMode mode);

// How the cap is applied. Default: the game has no choice yet, so the app's
// default applies. Driver: NVIDIA's Max Frame Rate in the game's profile (read at
// game start, safe with anti-cheat). Live: Flatline's own limiter inside the game
// (FlatlinePacer.dll), which applies changes on the next frame; single-player only;
// shown as "Flatline" since 1.21. Game (1.21): Flatline sets no cap and the user sets
// the target in the game's own limiter; Flatline only checks that the game holds it.
enum class LimiterEngine { Default = 0, Driver = 1, Live = 2, Game = 3 };
const wchar_t* LimiterEngineName(LimiterEngine engine);

// Does the game hold the target set in its own limiter? Fed the measured fps about
// once a second. A new answer must hold for `settleMs` first, so a loading screen
// or a short dip doesn't flip the status line back and forth.
enum class TargetFit { Unknown, Holding, Above, Below };
class TargetWatch {
public:
    // `fps` <= 0: no frames measured (game not in front). Returns the settled answer.
    TargetFit Update(double fps, int target, uint64_t nowMs, uint64_t settleMs = 3000);
    TargetFit Fit() const { return m_fit; }
    void Reset() { *this = TargetWatch{}; }
    // Classify one reading: within 3% (and at least 2 fps) of the target holds.
    static TargetFit Classify(double fps, int target);
private:
    TargetFit m_fit = TargetFit::Unknown;
    TargetFit m_pending = TargetFit::Unknown;
    uint64_t m_pendingSince = 0;
};

// The cap NVIDIA Reflex applies by itself with G-SYNC + V-SYNC:
// refresh - refresh^2 / 3600, rounded down (138 fps at 144 Hz). 0 when unknown.
int RecommendedCapFps(double maxRefreshHz);

struct GameRule {
    LimiterMode mode = LimiterMode::Off;
    int manualFps = 0;      // 0: not set yet.
    LimiterEngine engine = LimiterEngine::Default;
    // The user chose the in-game limiter although the game has anti-cheat.
    bool antiCheatOverride = false;
    // In-game pacing for this game: 0 smooth, 1 low latency, 2 NVIDIA (2.11, core/driver_pacing.h); -1 Auto (core/auto_pacing.h).
    int pacing = -1;
    // Motion clarity for this game (1.24): MotionMode as a number (0 off,
    // 1 black frames, 2 CRT beam, 3 Pulsar-style) and the game frame rate it runs
    // at (0: the first one offered for the display).
    int motionMode = 0;
    int motionFps = 0;
    // 1.31: 120 = run the display at 120 Hz for 60 fps while the game runs (the
    // "60 fps · display at 120 Hz" choice, or Auto settled on it: motionFps 0).
    int motionHz = 0;
    // 2.25: the mode it goes back to when it is turned on again (0: motion clarity was never on here), and when that first
    // was. Times are minutes since 1970; 0: not known.
    int motionKept = 0;
    int motionAdded = 0;
    int lastPlayed = 0;          // Noted for the games in the Motion tab's list only.
    std::wstring name{};         // The exe as Windows writes it ("Game.exe"), for that list.
    // 1.42: fixes for games with their own HDR (core/hdr_fix.h). Off by default.
    bool hdrFix = false;
    bool hdrBlackFloor = true;   // Gamma 2.2 shadows.
    bool hdrTonemap = true;      // Highlights fitted to the peak below.
    int hdrPeakNits = 0;         // 0: the display's peak.
    int hdrBrightness = 100;     // Percent, 50 to 200.
    int hdrGamePeakNits = 0;     // 1.50: the peak set in the game's HDR menu; 0: the game has none (10,000); -1: the display's own peak.
    // 1.43: SDR to HDR (core/sdr_hdr.h). Off by default.
    bool sdrHdr = false;
    int sdrHdrPeakNits = 0;      // 0: kSdrHdrDefaultPeakNits (500).
    bool sdrHdrLimit = true;     // Bright-scene limiter.
    bool sdrHdrSrgb = false;     // Decode with the sRGB curve (lighter shadows) instead of gamma 2.2.
    // 1.51: core::SdrHdrHighlights: 0 Off (colors only), 1 Normal, 2 Bright colors. Normal by default since 2.19: with
    // Off, turning SDR to HDR on hardly changed the picture.
    int sdrHdrHighlights = 1;
    int sdrHdrColors = 100;      // 2.19: the Colors slider, percent (core::SdrHdrColors).
    // 1.81: another tool in the game (ReShade, Luma) wraps new swap chains, so
    // Flatline's limiter joins this game as it starts (core/game_join.h). Set by
    // Flatline when it finds that, never by the user.
    bool joinAtStart = false;
    // 1.90 (Experimental): the cap steps down in heavy scenes, to loadCapLow at the least (core/load_cap.h).
    bool loadCap = false;
    int loadCapLow = 90;
    bool hideTearing = false;    // 2.24 (Experimental): frames wait for the display's refresh (core/tear_hide.h).
    // 2.01: the user was told that motion clarity and the HDR features load into this game (core::LoadAskFor).
    bool loadTold = false;

    bool LoadsFeatures() const { return motionMode != 0 || hdrFix || sdrHdr; }
    // "Flatline anyway" is for the limiter only: the features that load too start off and ask on their own.
    void AllowLimiterDespiteAntiCheat() { antiCheatOverride = true; if (motionMode) motionKept = motionMode; motionMode = 0; hdrFix = sdrHdr = false; }
};

// Per-app profile file (Profiles\Apps\<exe>.ini), one key per line:
//   exe=game.exe  mode=manual|nvidia|off  fps=120  method=default|driver|in-game|game
//   pacing=default|smooth|low-latency|nvidia (default: Auto)
//   anticheat-override=0|1
//   motion=off|black-frames|crt-beam|pulsar|steady-motion|display-strobing  motion-fps=72  motion-hz=0|120
//   hdr-fix=0|1  hdr-black-floor=0|1  hdr-tonemap=0|1  hdr-peak=0  hdr-brightness=100 (1.42)
//   hdr-game-peak=0 (1.50)
//   sdr-hdr=0|1  sdr-hdr-peak=0  sdr-hdr-limit=0|1  sdr-hdr-srgb=0|1 (1.43)
//   join-at-start=0|1 (1.81)
//   load-cap=0|1  load-cap-low=90 (1.90)
//   hide-tearing=0|1 (2.24)
//   motion-kept=off|black-frames|...  motion-added=0  last-played=0  name=Game.exe (2.25)
//   load-told=0|1 (2.01)
//   sdr-hdr-highlights=off|normal|bright-colors (1.51)
//   sdr-hdr-colors=100 to 200, percent (2.19)
std::wstring WriteAppProfile(const std::wstring& exe, const GameRule& rule);
// False when the text names no exe.
bool ReadAppProfile(const std::wstring& text, std::wstring& exe, GameRule& rule);
// File name for an exe's profile: "game.exe" -> "game.exe.ini", unsafe characters replaced.
std::wstring AppProfileFileName(const std::wstring& exe);

class GameRules {
public:
    // Keys are executable names, compared without case.
    GameRule Get(const std::wstring& exe) const;
    void Set(const std::wstring& exe, const GameRule& rule);
    // Not on a temporary: a range-for over Load().All() reads the list after it is gone.
    const std::map<std::wstring, GameRule>& All() const& { return m_rules; }
    const std::map<std::wstring, GameRule>& All() const&& = delete;

    void Read(std::wistream& in);
    void Write(std::wostream& out) const;

private:
    std::map<std::wstring, GameRule> m_rules;
};

struct DriverBackupEntry {
    std::wstring profileName;    // Profile SpikeBuster changed (or created).
    bool createdProfile = false; // SpikeBuster created it: restore deletes it.
    bool hadValue = false;       // The profile had its own frame-rate limit before.
    uint32_t value = 0;          // That value.
    bool predefined = false;     // The value was NVIDIA's predefined one.
};

class DriverBackup {
public:
    bool Has(const std::wstring& exe) const;
    DriverBackupEntry Get(const std::wstring& exe) const;
    void Set(const std::wstring& exe, const DriverBackupEntry& entry);
    void Remove(const std::wstring& exe);
    // The entry is about a profile Flatline made, but the driver now uses `currentProfile` for the game (2.08): a driver
    // installation can remove Flatline's profile and bring one of its own.
    bool Outdated(const std::wstring& exe, const std::wstring& currentProfile) const;
    bool Empty() const { return m_entries.empty(); }
    const std::map<std::wstring, DriverBackupEntry>& All() const& { return m_entries; }
    const std::map<std::wstring, DriverBackupEntry>& All() const&& = delete;

    void Read(std::wistream& in);
    void Write(std::wostream& out) const;

private:
    std::map<std::wstring, DriverBackupEntry> m_entries;
};

// What Flatline's own limiter means for the driver cap Flatline set (2.08). The driver reads a cap only when a game starts,
// so a game the limiter can't run in (anti-cheat) has to keep its cap after it closes.
// `neverRuns`: that was the case the last time the game ran. A game that only needs a restart for the limiter isn't one.
enum class DriverCapStep { Hold, Leave, Remove };   // Hold: the driver caps this game. Remove: Flatline's limiter does.
DriverCapStep StepForDriverCap(bool limiterCanRun, bool limiterRuns, bool gameRunning, bool neverRuns);

// The game the GPU power safeguard may close (process ids, 0 = none): the one being measured (2.08). With nothing measured,
// the limiter's game, but never an app picked by hand for the limiter.
uint32_t PowerCloseTarget(uint32_t measured, uint32_t limited, bool pickedByHand);

std::wstring LowerName(std::wstring value);

} // namespace spikebuster::core
