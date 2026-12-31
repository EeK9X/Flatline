// Flatline core: motion clarity paced by the display (1.60).
//
// Until 1.55 the refreshes motion clarity adds were presented from the game's
// own thread, inside its Present call. A game frame that came late therefore
// left the display repeating whatever refresh was last (a black one, or a
// partly lit step of the CRT beam's scan: a flash, or a beam held on part of
// the screen), and the Present call held the game for the added refreshes,
// which fought a game's own frame limiter (a 60 fps game dropped to 48).
//
// Now the display sets the pace. A presenter of Flatline's own, on its own
// thread and its own swap chain over the game's window, draws exactly one
// picture per display refresh, whatever the game does. The game's Present call
// only hands its finished frame over and goes on:
//
//   ScanCadence   which game-frame cycle each presented refresh belongs to and
//                 where in it the refresh starts (the shader's window start).
//   FrameQueue    the frames handed over and not shown yet, and the three the
//                 shader reads (frames c, c-1, c-2). A cycle that finds no new
//                 frame shows the last one again: a repeated picture (a stutter,
//                 as on a CRT), never a missed refresh.
//   The gate      (in DisplayPacedMotion) when the game may go on after handing
//                 a frame over, so its next frame is finished just before the
//                 cycle that shows it. It paces a game that could run faster to
//                 the scan; a game that is slower, or paces itself, is not held.
//   RefreshHealth the presenter's own refreshes: when several are missed in a
//                 short time (the PC can't keep time), the strobing stops and
//                 the picture is held steady at the same average brightness.
//   RefreshClock  the display's refresh period, measured from its vblank times.
//   DisplayPacedMotion ties them together; FlatlinePacer.dll and the
//                 display-timing simulation (tests/refresh_sim_tests.cpp) both
//                 run it, so the simulation tests the logic that ships.
//
// Times are in one unit throughout (QPC ticks in the DLL); `second` is one
// second in that unit. No Windows headers: unit tested on any platform. The
// callers serialize access (the DLL holds one lock around every call).
#pragma once

#include <cstdint>

namespace spikebuster::core {

// Subframe g covers [g, g + 1) in refreshes; cycle c's scan starts at c * ratio.
// A refresh belongs to the cycle its end falls in: g + 1 in (c * ratio, (c + 1) * ratio].
struct ScanCadence {
    double ratio = 2.0;
    double pos = 1.0;       // Window start of the last refresh planned.
    int64_t cycle = -1;

    struct Step {
        bool newCycle = false;     // This refresh is the first of its cycle.
        double windowStart = 0;    // Where the refresh starts in its cycle, in refreshes (-1..ratio - 1].
    };
    void Reset(double newRatio);
    Step Next();
};

// The frames the game handed over. Five image slots: three the shader reads,
// up to two waiting, and at least one free (or the oldest waiting, dropped).
class FrameQueue {
public:
    static constexpr int kSlots = 5;
    static constexpr int kMaxWaiting = 2;

    void Reset();
    // Game thread: the slot to copy the next frame into. Never one the shader
    // reads. When two frames already wait, the older is dropped and its slot reused.
    // `completedFence`: how far the GPU has come with the frame copies (1.64).
    // While the newest waiting frame's copy isn't finished, it makes room
    // instead of the oldest: the oldest is the first that can be shown, and
    // dropping it each time would leave a fast game with slow copies never shown at all.
    int AcquireWriteSlot(uint64_t completedFence = UINT64_MAX);
    // Game thread: the copy into `slot` was submitted; the GPU has finished it
    // once its progress reaches `fence`. `arrival` is when the game presented it.
    void Publish(int slot, uint64_t fence, double arrival);
    // Presenter, first refresh of a cycle: takes the oldest waiting frame the GPU
    // has finished. False: none, the frame shown stays (a repeated picture).
    bool Latch(uint64_t completedFence);

    // Frames c, c-1, c-2; -1 until the first frame came.
    const int* Shown() const { return m_shown; }
    bool HasFrame() const { return m_shown[0] >= 0; }
    int Waiting() const { return m_waitingCount; }
    // Steady motion (1.97): the newest frame the GPU has finished, waiting or shown, whatever
    // the cadence does with it. False: none yet.
    bool Newest(uint64_t completedFence, int& slot, double& arrival) const;
    double ShownArrival() const { return m_shownArrival; }

    uint64_t latched = 0;    // Cycles that started with a new frame.
    uint64_t repeated = 0;   // Cycles that showed the frame before again (after the first frame).
    uint64_t dropped = 0;    // Frames never shown (the game ran ahead of the scan).

private:
    struct Entry { int slot = -1; uint64_t fence = 0; double arrival = 0; };
    Entry m_waiting[kMaxWaiting];
    int m_waitingCount = 0;
    int m_shown[3]{-1, -1, -1};
    double m_shownArrival = 0;
};

// The presenter's own refreshes. A missed one (the display repeated a refresh
// because the next picture came too late) is a flash, so:
//   - three missed within 2 s stop the strobing ("hold": every refresh shows
//     the frame steadily at the same average brightness, so a miss can't be seen);
//   - it resumes once no refresh was missed for 5 s; held again within 30 s of
//     a resume, it waits 15 s, then 60 s; a minute without a miss resets that.
struct RefreshHealth {
    static constexpr int kStartDepth = 2;
    static constexpr int kMaxDepth = 3;
    bool hold = false;
    // Pictures the presenter keeps queued ahead of the display. Each one is a
    // refresh of lag and a refresh more that a stalled presenter can be late by
    // before the display runs dry. Starts at 2; every missed refresh adds one, up to 3.
    int depth = kStartDepth;
    uint64_t missed = 0;   // Refreshes missed in all.
    uint64_t holds = 0;    // Times the strobing stopped.

    void Reset(double oneSecond);
    // One presented refresh at `now`; `missedBefore`: refreshes the display
    // repeated since the one before. Returns true when `hold` changed.
    bool Update(double now, int missedBefore);
    double ResumeAfter() const;

private:
    double m_second = 1;
    double m_missTimes[3]{};
    int m_missCount = 0;
    double m_cleanSince = -1;
    double m_resumedAt = -1;
    int m_level = 0;
};

// The display's refresh period from its vblank times (count, time), as DXGI
// frame statistics give them. A long baseline, so the timestamps' jitter
// averages out; starts over when the numbers jump (a mode change).
struct RefreshClock {
    double period = 0;   // 0 until two vblanks were seen.

    void Reset(double nominalPeriod);
    void Observe(uint64_t count, double time);

private:
    double m_nominal = 0;
    uint64_t m_firstCount = 0, m_lastCount = 0;
    double m_firstTime = 0, m_lastTime = 0;
    bool m_have = false;
};

// 1.64: the proof that the display holds the presenter to one picture per
// refresh. Everything above assumes it: the presenter hands a picture over and
// the call comes back a refresh later. On the first real PC it came back at
// once (6,300 pictures a second on a 120 Hz display), so lit and dark pictures
// reached the screen in no order at all: violent flicker. Nothing may strobe
// unless this proof stands, and it starts unproven:
//   - the pictures may never run more than half a refresh ahead of the display
//     (each turn of plan, draw and present is measured against the refresh
//     period), and the display's own count shows no present beyond one per refresh;
//   - the display's queue has room at the start, after missed refreshes and
//     after the presenter waited itself, so up to two pictures may come back at
//     once then (catch-up) without counting against the proof;
//   - a second picture that isn't held within a second: this display does not
//     hold pictures. From then on the presenter waits for every refresh itself
//     (`selfPaced`), which is right on any display, and the proof stays lost;
//   - proven after 2 s of held pictures only; lost at the first picture that
//     isn't, and each loss doubles the proof needed (up to 64 s).
struct RefreshLock {
    static constexpr double kProofSeconds = 2.0;
    bool locked = false;     // Proven now: strobing may run.
    bool selfPaced = false;  // The display does not hold pictures: the caller waits for every refresh itself.
    uint64_t pictures = 0;   // Pictures looked at.
    uint64_t fast = 0;       // Pictures the display did not hold.
    uint64_t surplus = 0;    // Presents beyond one per refresh, by the display's own count.
    uint64_t losses = 0;     // Times the proof was lost after it stood.
    void Reset(double oneSecond);
    // One presented picture at `now`. `busy`: how long its turn took. `refresh`:
    // the display's refresh period. `surplusPresents`: presents beyond one per
    // refresh since the picture before, from the display's own count (0: none, or
    // it keeps no count). Returns true when the display did not hold this
    // picture: the caller then waits for the next refresh itself and says so (Waited).
    bool Update(double now, double busy, double refresh, int surplusPresents);
    void Waited() { m_ahead = -kCatchUp; }   // The display's queue ran empty meanwhile.
    double ProofNeeded() const;   // Seconds of held pictures the proof takes now.
private:
    double m_second = 1;
    double m_cleanSince = -1;
    uint64_t m_cleanPictures = 0;
    static constexpr double kCatchUp = 2.0;   // Pictures that may come back at once after missed refreshes.
    static constexpr double kFade = 0.98;
    double m_ahead = -kCatchUp;   // How far the pictures are ahead of the display, in refreshes.
    double m_lastUnheld = -1;
};

// 1.68: where each picture landed, by the display's own count (DXGI frame
// statistics: the number of the last picture that went up and the refresh it
// went up on). On the first real PC (1.66 check) the display never held the
// presenter; waiting for the vblank signal itself, Flatline got 17,509 presents
// on 17,506 refreshes in 146 s. Strobing paced that way needs every picture on
// a refresh of its own: a refresh without a new picture shows the lit or dark
// picture twice, and two pictures on one refresh lose one. Either is a blink.
// Measure only: this decides nothing.
struct LandingCheck {
    uint64_t pictures = 0;   // Pictures the display counted.
    uint64_t onTime = 0;     // ... that went up on the refresh right after the picture before.
    uint64_t shared = 0;     // Pictures that went up on the same refresh as another one.
    uint64_t repeats = 0;    // Refreshes that showed the picture before again.
    uint64_t slips = 0;      // Looks that found either (each would be a blink when strobing).
    uint64_t longest = 0;    // Most pictures in a row on time.
    // The refresh period, from the display's own vblank times one refresh apart:
    // steady with a fixed refresh, varying where G-SYNC or VRR sets it.
    uint64_t periodSamples = 0, periodOff = 0;   // periodOff: more than kPeriodTolerance from the nominal period.
    double periodMin = 0, periodMax = 0;
    // 1.72: the 1.68 check on the first real PC found 9% of refreshes more than 2%
    // off (7.6 to 19.9 ms at 120 Hz), with G-SYNC set to full screen only. A late
    // or early time stamp makes one refresh look long and the next short by the
    // same amount, so the two add up to two periods: that is noise in the time
    // stamps (periodNoise counts such pairs). A refresh that really took longer or
    // shorter (G-SYNC or VRR waiting for a picture, or a mode change) isn't made
    // up for by the next one: periodLong / periodShort. Each of those would be a
    // blink when strobing (a lit refresh held longer is a brighter flash).
    uint64_t periodNoise = 0, periodLong = 0, periodShort = 0;
    // 1.75: of periodLong, those within kWholeTolerance of a whole number (2 or more)
    // of periods: refreshes left out (Windows' compositor or the display skipped
    // them at a fixed refresh), not a refresh of another length (G-SYNC or VRR).
    uint64_t periodWhole = 0;
    static constexpr double kWholeTolerance = 0.05;
    // From the present call to the refresh the picture went up on, in the caller's time unit.
    uint64_t screenSamples = 0;
    double screenMin = 0, screenMax = 0, screenSum = 0;
    static constexpr double kPeriodTolerance = 0.02;

    // One look: `presents` new pictures went up on `refreshes` refreshes since the last one.
    void Observe(int presents, int refreshes);
    // Two vblanks one refresh apart, `period` apart in time; `nominal`: the display's period.
    void ObservePeriod(double period, double nominal);
    // 1.72: the next period sample won't follow the last one (a vblank wasn't seen):
    // an off sample waiting for its partner is judged alone.
    void PeriodGap();
    // A picture went up `delay` after its present call.
    void ObserveScreen(double delay);
    double ScreenAverage() const { return screenSamples ? screenSum / static_cast<double>(screenSamples) : 0.0; }
    // 1.77: from the game handing a frame over to the refresh it first went up on
    // (what motion clarity adds to the game's own latency), in the caller's time unit.
    uint64_t ageSamples = 0;
    double ageMin = 0, ageMax = 0, ageSum = 0;
    void ObserveAge(double age);
    double AgeAverage() const { return ageSamples ? ageSum / static_cast<double>(ageSamples) : 0.0; }

private:
    uint64_t m_run = 0;
    double m_pending = 0, m_pendingNominal = 0;   // An off sample waiting for the next one (0: none).
    void Judge(double period, double nominal);
};

// 1.77: when to hand each picture over. Composed by Windows,
// a picture goes up one refresh after the compositor takes it, and the compositor
// takes what was presented before its turn, shortly after a vblank. Presenting
// right after a vblank (1.64 to 1.76) shows a game frame that is up to a refresh
// older than it needs to be, and races the compositor for that refresh. Instead
// the presenter waits until `lead` before the next vblank, then takes the game's
// newest frame and presents. The lead is found on the display itself: it starts
// safe and shortens in small steps while every picture lands on its own refresh.
// A late picture (a refresh that showed the picture before again, or two pictures
// on one refresh) lengthens it at once and sets a floor that later steps don't go
// under, so a display finds its point with a few late pictures at most. Each late
// picture would be a blink when strobing. After a long stretch on time the floor
// comes down a step at a time, so stray late pictures don't keep it up for good.
struct PresentLead {
    static constexpr double kStartMs = 3.0;     // Safe on any compositor that takes pictures at the vblank.
    static constexpr double kMinMs = 0.5;       // The draw and the present call need about this.
    static constexpr double kStepMs = 0.1;      // Shorter by this ...
    static constexpr int kCleanToStep = 240;    // ... after this many pictures on time (2 s at 120 Hz).
    static constexpr double kBackOffMs = 1.0;   // Longer by this after a late picture.
    static constexpr double kMarginMs = 0.25;   // The floor: this much above a lead that was late.
    static constexpr double kMaxMs = 20.0;      // Longer than any refresh: presents right after the vblank.
    // 1.83: and no more than this share of the refresh. EeK's 1.81 run (fixed refresh, Flatline's
    // window straight to the display): 9 slips in 193 s pushed the lead to 9.4 ms, more than the
    // 8.3 ms refresh, and the slips kept coming: they weren't late pictures, and the longer lead
    // only added lag (game frame to screen 16.4 ms on average, 12.3 ms the run before).
    static constexpr double kMaxShare = 0.25;
    static constexpr int kFloorHold = 36000;    // Pictures on time (5 min at 120 Hz) before the floor comes down a step:
                                                // a stray late picture (a hitch elsewhere) doesn't cost the gain for good.
    double lead = 0;      // In the caller's time unit.
    uint64_t lates = 0;   // Late pictures that lengthened it.

    void Reset(double oneMs);
    // How long after a vblank to present, for a refresh `period` long (0: at once).
    double Offset(double period) const;
    // `period`: the refresh, for the kMaxShare cap (0: not known, kMaxMs only).
    void Landed(bool late, double period = 0);
    double Floor() const { return m_floor; }

private:
    double m_ms = 1, m_floor = 0;
    int m_clean = 0, m_sinceLate = 0;
};

// 2.00, steady motion: PresentLead's timing, also where the display waits for pictures (G-SYNC or VRR,
// which can be on for Flatline's window whatever the driver was told).
//
// The vblank signal says that the display is done with a picture. At a fixed rate the next one goes up
// at that moment. With VRR it does too, when a picture is ready by then. When none is, the display
// waits and shows the next one the moment it comes. PresentLead alone never recovers from that: the
// signal comes, the thread waits for most of a refresh, the picture goes up at once and stays for a
// whole refresh, and only then comes the next signal. The first real TV ran at 79 refreshes a second
// that way instead of 144 (1.99: 5.15 ms of waiting + 0.57 ms of drawing + 6.94 ms on the screen),
// each picture up later than the moment it was drawn for: camera pans stuttered.
//
// So two signals much more than a refresh apart mean that a picture came too late. The next one then
// goes out at once, and the one after it by the clock, without waiting for a signal: it is ready before
// the display is done, and all is as before. At a fixed rate this changes nothing on the screen: the
// second one takes the place of the first. Only the signals count here, not how long drawing seems to
// take: after a hiccup of the graphics card that is far off for a while.
class SteadyPace {
public:
    void Reset() { *this = SteadyPace{}; }
    // A picture was handed over.
    void Handed(double at);
    // True: as always. False: the next picture goes out at once, or by the clock.
    bool BySignal() const { return m_next == Go::BySignal; }
    // Now, at the signal or, without waiting for one, by the clock: when to hand the next picture over.
    // `offset`: PresentLead's; `drawing`: what the graphics card needs for it.
    double Next(double now, double period, double offset, double drawing);
    // The next picture goes out at once: a display that waits shows it as soon as it is done.
    bool AtOnce() const { return m_next == Go::AtOnce; }

private:
    enum class Go { BySignal, AtOnce, ByClock };
    Go m_next = Go::BySignal;
    double m_handed = 0;
    double m_from = 0;   // The last signal, or when the picture that went out at once did (0: none yet).
};

// Whether the presenter may strobe now. `allowed`: core::MotionStrobeAllowed
// (core/motion.h), as the app says it. `selfTest`: the build's own test game
// (never a real game). `selfTestFree`: its runs that test the strobing itself
// (cycles, light per row), not the proof: the build machine's display misses
// refreshes, so the proof can't be counted on there.
constexpr bool MotionMayStrobe(bool allowed, bool selfTest, bool selfTestFree, bool locked) {
    return selfTest ? (selfTestFree || locked) : (allowed && locked);
}

// What one refresh shows.
struct RefreshPlan {
    bool show = false;         // False: no frame came yet, nothing to draw.
    bool hold = false;         // Steady picture, no strobe (RefreshHealth).
    int queueDepth = RefreshHealth::kStartDepth;   // Pictures to keep queued ahead of the display.
    bool newCycle = false;
    bool latched = false;      // A new game frame started this cycle.
    double windowStart = 0;    // The shader's window start for this refresh.
    int slots[3]{-1, -1, -1};  // Image slots of frames c, c-1, c-2.
};

class DisplayPacedMotion {
public:
    // `ratio`: refreshes per game frame. `paceGame` false: the game is never held.
    void Reset(double ratio, double oneSecond, bool paceGame = true);

    // 2.17: whether the game is timed to the scan (it strobes, or is about to). While the display is
    // still being checked nothing depends on when the game's frames come, so it is only kept from running
    // faster than the scan's rate, by the clock. The scan can't slow it down then: on the first real TV
    // the pictures came at half their rate, and a 60 fps game was held to 46.
    void TimeGame(bool on) { m_timeGame = on; }

    // --- Game thread, once per game frame ---
    int AcquireWriteSlot(uint64_t completedFence = UINT64_MAX) { return m_queue.AcquireWriteSlot(completedFence); }
    // Returns when the game may go on (at or before `arrival`: at once).
    double Publish(int slot, uint64_t fence, double arrival);

    // --- Presenter thread, once per refresh it presents ---
    // `wake`: now. `refreshTicks`: the display's refresh period. `missedBefore`:
    // refreshes the display repeated since the last call. `completedFence`: how
    // far the GPU has come with the game's frame copies.
    RefreshPlan BeginRefresh(double wake, double refreshTicks, int missedBefore, uint64_t completedFence);

    const FrameQueue& Queue() const { return m_queue; }
    const RefreshHealth& Health() const { return m_health; }
    double Ratio() const { return m_cadence.ratio; }
    uint64_t refreshes = 0;      // Refreshes planned.
    uint64_t gatedFrames = 0;    // Game frames that were held for the scan.
    // The game sets its own pace and it is slower than the scan (its own frame
    // limiter, or it can't draw faster): holding it could only cost it frames, so
    // it is left alone until it runs ahead of the scan again.
    bool selfPaced = false;
    double lastWait = 0;         // How long the last game frame was held.
    double margin = 0;           // Safety before a cycle's start the game is asked to finish by (adapts).

private:
    double LatchTime(int64_t cyclesAhead) const;
    double IdealStart(int64_t cyclesAhead) const;

    ScanCadence m_cadence;
    FrameQueue m_queue;
    RefreshHealth m_health;
    double m_second = 1;
    bool m_paceGame = true;
    bool m_timeGame = true;
    // The last cycle start the presenter planned: its time, the refresh's window
    // start there and the refresh period, from which the next cycles follow.
    bool m_haveAnchor = false;
    double m_anchorWake = 0;
    double m_anchorWindowStart = 0;
    double m_refresh = 0;
    double m_wakeFloor = 0;      // The presenter's wake times without their delays (their lower edge).
    // The game's pace.
    double m_lastRelease = 0;
    bool m_lastGated = false;
    static constexpr int kWorkWindow = 16;
    double m_work[kWorkWindow]{};   // The last frames' times from letting the game go to its next frame.
    int m_workCount = 0;
    int m_workNext = 0;
    double WorkEstimate() const;
    double m_lastTarget = 0;     // When the frame now being drawn was asked for.
    static constexpr int kAloneWindow = 64;
    int m_aloneFrames = 0;       // Frames since it was left alone (or since the last look at its pace),
    double m_aloneSince = 0;     // and when the first of them came.
    int m_lateInARow = 0;        // Frames in a row that came after that.
    uint64_t m_seenDropped = 0;
    double m_marginExtra = 0;
    double m_cleanSince = 0;
};

} // namespace spikebuster::core
