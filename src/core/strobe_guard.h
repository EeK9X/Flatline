// Flatline core: whether motion clarity may strobe on this PC right now.
//
// Strobing is only safe when every picture goes up on a refresh of its own and
// every refresh lasts equally long. A picture shown twice, a picture lost or a
// refresh held longer changes the light the eye gets: a blink. The first real PC
// (1.63) blinked all the time, and later check builds showed why trusting one
// number isn't enough: with G-SYNC on, the display counted one picture per
// refresh while the refreshes themselves were 7 to 20 ms long.
//
// So two things have to agree, for every picture, before anything strobes:
//   the display's count of pictures and refreshes (one new picture each refresh);
//   the display's clock (each refresh takes as long as the display mode says:
//   core::RefreshClock measures the period and stays within 5% of the mode's).
//
// While they are checked the picture is steady, so a display that fails costs
// nothing. Once the proof stands, the first picture that fails ends the strobing
// with the very next picture, and the proof starts over and takes longer. The
// third such failure ends it for the rest of the game: a display that keeps
// slipping can show three blinks in one game and no more.
//
// 2.17: the check itself ends too. On the first real TV that ran it, it failed 33
// times a second and still said "checking" after 508 seconds. A display that fails
// all the time is given up on, any other after a few times the proof's length (kPatience).
// 2.17 took 5 bad seconds for that, from the first picture on. Picking a mode in a running game
// switches the display's rate and holds the game up for a moment, so displays that only had to settle were
// given up on too: now the first seconds don't count, and it takes 15 bad ones.
//
// Fed with the raw numbers of DXGI frame statistics, once per picture. The
// simulation in tests/strobe_sim.h runs this class. No Windows headers.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace spikebuster::core {

enum class StrobeFault : int32_t {
    None = 0,
    NoTiming = 1,   // The display reports no timing (or stopped): nothing can be proven.
    Repeat = 2,     // The last refresh had no new picture: the one before showed again.
    Lost = 3,       // Two pictures on one refresh: one was never seen.
    Period = 4,     // A refresh really took longer or shorter (G-SYNC, VRR, a refresh left out).
    Stalled = 5,    // No new picture went up for several refreshes.
};
// Where the proof stands: running (a steady picture meanwhile), reached, or given up for this game.
enum class StrobeProof : int32_t { Checking = 0, Proven = 1, GaveUp = 2 };

// One look at the display's own numbers (DXGI_FRAME_STATISTICS), times in the caller's unit.
struct DisplayLook {
    bool timed = false;           // The numbers below are there.
    double now = 0;
    uint32_t shownPicture = 0;    // PresentCount: the last picture that went up,
    uint32_t shownRefresh = 0;    // PresentRefreshCount: and the refresh it went up on.
    uint32_t syncRefresh = 0;     // SyncRefreshCount: the last refresh,
    double syncTime = 0;          // SyncQPCTime: and when it was.
};

class StrobeGuard {
public:
    // Clean seconds the proof takes: at first, after one failure, after two. Until 2.16 120, 300 and 600.
    // The length decides how often a display that slips now and then gets to strobe at all: with one slip a
    // minute the first proof passes 78 times in 100, not 14. What keeps it safe doesn't depend on it: the
    // first miss ends the strobing, and the third ends it for the game (docs/MOTION_CLARITY.md, 2.17).
    static constexpr int kMaxFailures = 3;
    static constexpr double kProofSeconds[kMaxFailures] = {15, 60, 120};
    // When the check is hopeless: this many more bad seconds (kBadFaults failed checks each) than fair ones since the
    // last clean second, or this many times the proof's length (kLeastPatience at least: the one real TV measured missed 111 refreshes in its first 2 minutes, then none in 12) without reaching it, or no numbers
    // from the display for kBlindSeconds. Bad seconds count once the display has had kSettleSeconds.
    static constexpr int kBadSeconds = 15, kBadFaults = 3;
    static constexpr double kSettleSeconds = 10;
    static constexpr double kPatience = 3, kLeastPatience = 150, kBlindSeconds = 8;
    static constexpr double kPeriodTolerance = 0.05;  // Of a refresh: 5% more light on one refresh can't be seen as a flash.
    static constexpr int kBlindRefreshes = 3;         // No numbers, or no new picture, for this long: a failure.

    // A new game: everything forgotten, the failures too.
    void Reset(double oneSecond);
    bool Ready() const { return m_second > 0; }
    // The window was hidden or shown, or the display mode changed: the proof
    // starts over. Not a failure, as nothing was strobing across it.
    void Restart();
    // Motion clarity was turned off and on: a check that was given up as hopeless may try again
    // (nothing strobed). Failures stay: they were blinks.
    void TryAgain();
    // Once per picture, before it is drawn. `period`: core::RefreshClock's.
    void Look(const DisplayLook& look, double period);

    bool MayStrobe() const { return m_proven; }
    bool Hopeless() const { return m_hopeless; }   // Given up on before the proof was reached.
    bool GaveUp() const { return failures >= kMaxFailures || m_hopeless; }
    StrobeProof State() const { return m_proven ? StrobeProof::Proven : GaveUp() ? StrobeProof::GaveUp : StrobeProof::Checking; }
    double ProofNeeded() const { return kProofSeconds[failures < kMaxFailures ? failures : kMaxFailures - 1]; }   // Seconds.
    double CleanSeconds() const { return m_clean / m_second; }

    int failures = 0;             // The proof stood and a picture failed: a blink, had it strobed.
    uint64_t faults = 0;          // Every failed check, while the proof was still running too.
    uint64_t proofs = 0;          // Times the proof was reached.
    StrobeFault last = StrobeFault::None;

private:
    void Fault(StrobeFault what);
    void Check(const DisplayLook& look, double period);
    void Patience(double now, bool blind);
    double m_second = 0;          // In the caller's unit; 0 until Reset.
    bool m_proven = false;
    bool m_have = false;
    DisplayLook m_seen;           // The last look with numbers.
    double m_clean = 0;           // Checked time since the last fault.
    double m_suspect = 0;         // A refresh off by this much; the next one tells a real one from a late time stamp.
    double m_newAt = 0;           // When the last new picture was seen, by the caller's clock.
    bool m_hopeless = false;
    double m_lookedAt = 0;        // The last look (0: none since the window came up).
    double m_checking = 0;        // Time spent on this proof so far, over every Restart (less the clean stretch it cut short),
    double m_blind = 0;           // and without numbers, in a row.
    double m_inSecond = 0;        // Of the second being judged: how much has passed,
    uint64_t m_faultsBefore = 0;  // and the faults before it.
    int m_badSeconds = 0;         // Bad ones, less the fair ones between them.
    double m_settled = 0;         // Time looked at since the last Restart.
    int32_t m_behind = 0;         // Refreshes from the last picture's to the newest one: the same at every look, or one had no new picture.
};

// The gentle way into strobing and out of it (1.89). Going straight from a steady
// picture to full strobing puts one extra lit refresh into the light the eye adds
// up: a 17% flicker at 120 Hz, each time it starts or stops. So it grows out of
// the steady picture over a second, in both directions around it, and the light
// over each cycle stays the same all the way. A stop can't wait (a picture just
// failed): the first steady picture is darker or brighter instead, by the light
// the strobe was off its middle (a second one where one can't make up for it).
class StrobeEase {
public:
    static constexpr double kFadeSeconds = 1.0;

    // Once per picture, before it is drawn. `strobe`: it belongs to the strobing;
    // `ratio`: pictures per cycle; `seconds`: how long one is up; `wholeScreen`:
    // the whole screen lights at once (a rolling scan's light is even as it is).
    void Next(bool strobe, bool newCycle, double ratio, double seconds, bool wholeScreen);

    double depth = 0;             // This picture's strobe: 0 steady, 1 full.
    double level = 1;             // Not strobed: its light against the steady picture's.

private:
    double m_off = 0;             // Light given so far beyond the strobe's middle, in steady pictures.
};

// Strobing on and off, and how bright the picture is while it is off (1.98). Strobing
// gives off less light than the game's own picture, so a check that ran at that light
// would darken the game for minutes. It runs at the game's own brightness instead: once
// the proof stands the picture dims over two seconds, and only then does it strobe.
// After a stop, which is at once, the picture comes back up the same way.
class StrobeSwitch {
public:
    static constexpr double kGlideSeconds = 2.0;
    // Once per picture, before it is drawn; true when it strobes. `may`: the proof stands. `seconds`: how long a
    // picture is up. `atOnce`: no dimming first (the build's own test of the strobing itself).
    bool Next(bool may, bool newCycle, double seconds, bool atOnce = false) {
        m_at = atOnce ? 1.0 : std::clamp(m_at + (may ? seconds : -seconds) / kGlideSeconds, 0.0, 1.0);
        if (!may) m_on = false;
        else if (newCycle && m_at >= 1) m_on = true;   // At a cycle's start only.
        return m_on;
    }
    bool On() const { return m_on; }
    bool AtRest() const { return !m_on && m_at <= 0; }   // As the game draws it.
    // The light of a steady picture, `gain` being the strobing's: even steps to the eye.
    double SteadyGain(double gain) const { return gain > 0 ? std::pow(gain, m_at) : gain; }

private:
    double m_at = 0;              // 0: as the game draws it; 1: as bright as the strobing.
    bool m_on = false;
};

// Whether Flatline.exe still runs (1.98): it counts a number up at least once a second.
// A strobe with nothing left to turn it off must not go on.
class AppWatch {
public:
    static constexpr double kGoneSeconds = 10.0;
    bool There(uint32_t beat, double now) {
        if (beat != m_beat || m_at < 0) { m_beat = beat; m_at = now; }
        return now - m_at < kGoneSeconds;
    }

private:
    uint32_t m_beat = 0;
    double m_at = -1;             // Seconds: when it last changed.
};

// Whether the steady pictures in waiting work here (1.89). One goes up when the PC
// stops for a moment, which is rare. A display that keeps showing them doesn't let
// the next picture replace them, so they cost the game refreshes: no more of them then.
class StandbyCheck {
public:
    static constexpr uint32_t kFew = 20;     // Shown this often, whatever the share: could still be the PC.
    static constexpr uint32_t kShare = 50;   // And more than one of this many.
    void Sent() { ++m_sent; }
    void Shown() { ++m_shown; }
    bool Works() const { return m_shown < kFew || m_shown * kShare <= m_sent; }

private:
    uint64_t m_sent = 0, m_shown = 0;
};

} // namespace spikebuster::core
