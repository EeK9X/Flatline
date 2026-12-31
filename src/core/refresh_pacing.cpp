#include "core/refresh_pacing.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

namespace {
// A refresh whose end falls this close to a cycle's end still belongs to it
// (2.4 refreshes per frame isn't exact in binary).
constexpr double kCycleSlack = 1e-6;
} // namespace

// ---------------------------------------------------------------------------
// ScanCadence
// ---------------------------------------------------------------------------

void ScanCadence::Reset(double newRatio) {
    ratio = newRatio >= 1.0 ? newRatio : 1.0;
    pos = ratio - 1.0;   // As if the cycle before just ended: the next refresh starts cycle 0 at 0.
    cycle = -1;
}

ScanCadence::Step ScanCadence::Next() {
    Step step;
    pos += 1.0;
    if (pos + 1.0 > ratio + kCycleSlack) {
        pos -= ratio;
        ++cycle;
        step.newCycle = true;
    }
    step.windowStart = pos;
    return step;
}

// ---------------------------------------------------------------------------
// FrameQueue
// ---------------------------------------------------------------------------

void FrameQueue::Reset() { *this = FrameQueue{}; }

int FrameQueue::AcquireWriteSlot(uint64_t completedFence) {
    if (m_waitingCount >= kMaxWaiting) {
        ++dropped;
        if (m_waiting[m_waitingCount - 1].fence > completedFence) {
            // The newest one's copy isn't finished: the oldest stays (it is the first that can be shown), the newest goes.
            return m_waiting[--m_waitingCount].slot;
        }
        // The game ran ahead of the scan: the oldest waiting frame is never shown.
        const int slot = m_waiting[0].slot;
        for (int i = 1; i < m_waitingCount; ++i) m_waiting[i - 1] = m_waiting[i];
        --m_waitingCount;
        return slot;
    }
    for (int s = 0; s < kSlots; ++s) {
        bool used = s == m_shown[0] || s == m_shown[1] || s == m_shown[2];
        for (int i = 0; i < m_waitingCount && !used; ++i) used = m_waiting[i].slot == s;
        if (!used) return s;
    }
    return -1;   // Not reached: three shown and one waiting leave one of five free.
}

void FrameQueue::Publish(int slot, uint64_t fence, double arrival) {
    if (slot < 0 || slot >= kSlots || m_waitingCount >= kMaxWaiting) return;
    m_waiting[m_waitingCount++] = Entry{slot, fence, arrival};
}

bool FrameQueue::Newest(uint64_t completedFence, int& slot, double& arrival) const {
    for (int i = m_waitingCount - 1; i >= 0; --i)
        if (m_waiting[i].fence <= completedFence) {
            slot = m_waiting[i].slot;
            arrival = m_waiting[i].arrival;
            return true;
        }
    slot = m_shown[0];
    arrival = m_shownArrival;
    return slot >= 0;
}

bool FrameQueue::Latch(uint64_t completedFence) {
    if (m_waitingCount > 0 && m_waiting[0].fence <= completedFence) {
        const Entry next = m_waiting[0];
        for (int i = 1; i < m_waitingCount; ++i) m_waiting[i - 1] = m_waiting[i];
        --m_waitingCount;
        if (m_shown[0] < 0) {
            m_shown[0] = m_shown[1] = m_shown[2] = next.slot;   // The first frame: there is none before it.
        } else {
            m_shown[2] = m_shown[1];
            m_shown[1] = m_shown[0];
            m_shown[0] = next.slot;
        }
        m_shownArrival = next.arrival;
        ++latched;
        return true;
    }
    if (m_shown[0] >= 0) {
        // The same picture again: it is now frame c and frame c-1.
        m_shown[2] = m_shown[1];
        m_shown[1] = m_shown[0];
        ++repeated;
    }
    return false;
}

// ---------------------------------------------------------------------------
// RefreshHealth
// ---------------------------------------------------------------------------

void RefreshHealth::Reset(double oneSecond) {
    *this = RefreshHealth{};
    m_second = oneSecond > 0 ? oneSecond : 1;
}

double RefreshHealth::ResumeAfter() const {
    static constexpr double kSeconds[3]{5.0, 15.0, 60.0};
    return kSeconds[std::clamp(m_level, 0, 2)] * m_second;
}

bool RefreshHealth::Update(double now, int missedBefore) {
    bool changed = false;
    if (m_cleanSince < 0) m_cleanSince = now;
    if (missedBefore > 0) {
        missed += static_cast<uint64_t>(missedBefore);
        m_cleanSince = now;
        if (depth < kMaxDepth) ++depth;
        if (!hold) {
            // One event however many refreshes it cost: it was one glitch on screen.
            if (m_missCount == 3) { m_missTimes[0] = m_missTimes[1]; m_missTimes[1] = m_missTimes[2]; m_missCount = 2; }
            m_missTimes[m_missCount++] = now;
            if (m_missCount == 3 && now - m_missTimes[0] <= 2.0 * m_second) {
                hold = true;
                ++holds;
                m_level = m_resumedAt >= 0 && now - m_resumedAt < 30.0 * m_second ? std::min(m_level + 1, 2) : 0;
                m_missCount = 0;
                changed = true;
            }
        }
    }
    if (hold && now - m_cleanSince >= ResumeAfter()) {
        hold = false;
        m_resumedAt = now;
        changed = true;
    }
    if (!hold && m_level > 0 && m_resumedAt >= 0 && now - m_resumedAt > 60.0 * m_second && now - m_cleanSince > 60.0 * m_second) m_level = 0;
    return changed;
}

// ---------------------------------------------------------------------------
// RefreshClock
// ---------------------------------------------------------------------------

void RefreshClock::Reset(double nominalPeriod) {
    *this = RefreshClock{};
    m_nominal = nominalPeriod > 0 ? nominalPeriod : 0;
    period = m_nominal;
}

void RefreshClock::Observe(uint64_t count, double time) {
    constexpr uint64_t kMinSpan = 30;        // Refreshes before the measurement is used.
    constexpr uint64_t kBaseline = 4000;     // The baseline slides forward in steps of this many.
    const bool jumped = m_have && (count < m_lastCount || count - m_lastCount > 100000 || time < m_lastTime);
    if (!m_have || jumped) {
        m_have = true;
        m_firstCount = m_lastCount = count;
        m_firstTime = m_lastTime = time;
        if (jumped) period = m_nominal;
        return;
    }
    if (count == m_lastCount) return;
    const uint64_t span = count - m_firstCount;
    if (span >= kMinSpan) {
        const double measured = (time - m_firstTime) / static_cast<double>(span);
        // A measurement far from the mode's own rate means the numbers aren't one clock: start over.
        if (m_nominal > 0 && std::fabs(measured - m_nominal) > 0.05 * m_nominal) {
            m_firstCount = m_lastCount = count;
            m_firstTime = m_lastTime = time;
            period = m_nominal;
            return;
        }
        period = measured;
    }
    if (span >= 2 * kBaseline) {
        // Keep the baseline long but recent: move its start to the middle.
        const uint64_t half = span / 2;
        m_firstTime += (time - m_firstTime) * static_cast<double>(half) / static_cast<double>(span);
        m_firstCount += half;
    }
    m_lastCount = count;
    m_lastTime = time;
}

// ---------------------------------------------------------------------------
// DisplayPacedMotion
// ---------------------------------------------------------------------------

namespace {
constexpr double kBaseMarginMs = 1.0;     // The game's frame is asked to be there this long before its cycle starts.
constexpr double kMarginStepMs = 0.5;     // Added each time a paced frame still came late,
constexpr double kMarginMaxExtraMs = 4.0; // up to this much; taken back slowly.
constexpr double kAssignGuardMs = 0.25;   // A frame this close to a cycle's start may not make it.
} // namespace

void DisplayPacedMotion::Reset(double ratio, double oneSecond, bool paceGame) {
    *this = DisplayPacedMotion{};
    m_second = oneSecond > 0 ? oneSecond : 1;
    m_paceGame = paceGame;
    m_cadence.Reset(ratio);
    m_health.Reset(m_second);
    margin = kBaseMarginMs * m_second / 1000.0;
}

// When the presenter plans the first refresh of the cycle `cyclesAhead` after
// the anchor's (the anchor's own was planned at m_anchorWake).
double DisplayPacedMotion::LatchTime(int64_t cyclesAhead) const {
    const double x = -m_anchorWindowStart + static_cast<double>(cyclesAhead) * m_cadence.ratio;
    return m_anchorWake + std::floor(x + kCycleSlack) * m_refresh;
}

// Where that cycle's scan starts on the same clock: evenly spaced, at or after its first refresh's start.
double DisplayPacedMotion::IdealStart(int64_t cyclesAhead) const {
    return m_anchorWake + (-m_anchorWindowStart + static_cast<double>(cyclesAhead) * m_cadence.ratio) * m_refresh;
}

// How long the game takes from being let go to handing over its next frame:
// the second longest of the last 16 frames. One slow frame (a hitch) doesn't
// count; a game that got slower counts after two frames, and a game that got
// faster after 16. 0: not known yet.
double DisplayPacedMotion::WorkEstimate() const {
    double top = 0, second = 0;
    for (int i = 0; i < m_workCount; ++i) {
        const double w = m_work[i];
        if (w > top) { second = top; top = w; }
        else if (w > second) second = w;
    }
    return m_workCount >= 2 ? second : top;
}

double DisplayPacedMotion::Publish(int slot, uint64_t fence, double arrival) {
    m_queue.Publish(slot, fence, arrival);
    const double cycle = m_cadence.ratio * m_refresh;
    if (m_lastRelease > 0) {
        const double work = arrival - m_lastRelease;
        if (work > 0 && work < 0.25 * m_second) {
            m_work[m_workNext] = work;
            m_workNext = (m_workNext + 1) % kWorkWindow;
            if (m_workCount < kWorkWindow) ++m_workCount;
        }
    }
    // A game whose frames keep coming after the time they were asked for,
    // whenever it was let go, sets its own pace (its own frame limiter, or it
    // can't draw faster). If that pace is slower than the scan, timing it would
    // only use up the room it has before each cycle and make it miss cycles
    // sooner, so from the fifth such frame in a row it is left alone.
    if (m_lastTarget > 0 && arrival > m_lastTarget) {
        if (++m_lateInARow >= 5 && !selfPaced) { selfPaced = true; m_aloneFrames = 0; }
    } else {
        m_lateInARow = 0;
    }
    // Left alone, its own pace shows: over 64 frames, are they closer together
    // than the scan's cycles? Then it is faster than the scan after all (it only
    // started out of step, or its limiter is set a little above the scan's rate)
    // and it is timed again, before its frames pile up and one has to be dropped.
    if (selfPaced) {
        if (m_aloneFrames == kAloneWindow) {
            if ((arrival - m_aloneSince) / kAloneWindow < cycle * (1.0 - 1e-4)) { selfPaced = false; m_lateInARow = 0; }
            m_aloneFrames = 0;
        }
        if (m_aloneFrames == 0) m_aloneSince = arrival;
        ++m_aloneFrames;
    }
    double release = arrival;
    lastWait = 0;
    m_lastGated = false;
    m_lastTarget = 0;
    if (m_paceGame && !m_timeGame) {
        // A little under a cycle, so that a game with a limiter of its own at the same rate isn't held twice.
        const double due = m_lastRelease + 0.99 * cycle;
        if (m_lastRelease > 0 && due > arrival) {
            release = std::min(due, arrival + cycle);
            lastWait = release - arrival;
        }
    } else if (m_paceGame && m_haveAnchor && m_refresh > 0 && arrival - m_anchorWake < 4.0 * cycle) {
        // The first cycle this frame can still make, and the one that shows it
        // (a frame waiting ahead of it goes first).
        const double guard = kAssignGuardMs * m_second / 1000.0;
        int64_t first = 1;
        while (first < 8 && LatchTime(first) <= arrival + guard) ++first;
        const int ahead = std::max(0, m_queue.Waiting() - 1);
        const int64_t next = first + ahead + 1;
        // The game's next frame should be there before that cycle's first refresh
        // is planned. At a fractional ratio that refresh starts up to one refresh
        // before the cycle does; the game is still let go evenly, a whole refresh early.
        const bool fractional = std::fabs(m_cadence.ratio - std::round(m_cadence.ratio)) > 1e-3;
        const double target = IdealStart(next) - (fractional ? m_refresh : 0.0) - margin;
        // A frame was dropped since the last one: the game runs ahead of the scan after all.
        if (m_queue.dropped != m_seenDropped) { m_seenDropped = m_queue.dropped; selfPaced = false; }
        // Until the game's own time is known there is nothing to time: it goes on at once.
        const double work = WorkEstimate();
        double at = arrival;
        if (!selfPaced) {
            if (work > 0) at = target - work;
            // No room left for another frame (the game is ahead, whatever its frames
            // took): it goes on when the next cycle has taken the oldest one.
            if (m_queue.Waiting() >= FrameQueue::kMaxWaiting) {
                int64_t soonest = 1;
                while (soonest < first && LatchTime(soonest) <= arrival) ++soonest;
                at = std::max(at, LatchTime(soonest) + guard);
            }
        }
        at = std::min(at, arrival + 1.25 * cycle);
        m_lastTarget = target;
        if (at > arrival) {
            release = at;
            lastWait = at - arrival;
            m_lastGated = true;
            ++gatedFrames;
        }
    }
    m_lastRelease = release;
    return release;
}

void RefreshLock::Reset(double oneSecond) {
    *this = RefreshLock{};
    m_second = oneSecond > 0 ? oneSecond : 1;
}

double RefreshLock::ProofNeeded() const {
    return kProofSeconds * static_cast<double>(1u << std::min<uint64_t>(losses, 5));
}

bool RefreshLock::Update(double now, double busy, double refresh, int surplusPresents) {
    ++pictures;
    bool notHeld = true;   // Without the display's period there is nothing to prove.
    if (refresh > 0 && !selfPaced) {
        // How far the pictures have run ahead of the display, in refreshes. A turn
        // shorter than a refresh adds to it, a longer one takes away (down to the
        // two pictures the queue has room for after missed refreshes), and it
        // fades, so a period that is known a fraction of a percent off never adds up.
        m_ahead = std::max(-kCatchUp, m_ahead * kFade + (refresh - std::max(0.0, busy)) / refresh);
        notHeld = m_ahead > 0.5;
        if (notHeld) {
            // Twice within a second: this display does not hold pictures.
            if (m_lastUnheld >= 0 && now - m_lastUnheld < m_second) selfPaced = true;
            m_lastUnheld = now;
            m_ahead = 0;   // The caller waits for the refresh itself: in step again (Waited).
        }
    }
    if (notHeld) ++fast;
    if (surplusPresents > 0) surplus += static_cast<uint64_t>(surplusPresents);
    const bool bad = notHeld || surplusPresents > 0;
    if (bad) {
        if (locked) ++losses;
        locked = false;
        m_cleanSince = now;
        m_cleanPictures = 0;
    } else if (m_cleanSince < 0) {
        m_cleanSince = now;
        m_cleanPictures = 0;
    } else {
        ++m_cleanPictures;
        const double need = ProofNeeded() * m_second;
        const double span = now - m_cleanSince, shown = static_cast<double>(m_cleanPictures) * refresh;
        // More pictures than the stretch has refreshes: not one per refresh, however each turn looked.
        if (shown > 1.05 * span + 2.0 * refresh) {
            if (locked) ++losses;
            locked = false;
            m_cleanSince = now;
            m_cleanPictures = 0;
        }
        // Held for the whole stretch, and by enough pictures that it was the display that set the pace.
        else if (!locked && span >= need && shown >= 0.5 * need) locked = true;
    }
    return notHeld;
}

void LandingCheck::Observe(int presents, int refreshes) {
    if (presents <= 0 || refreshes < 0) return;
    pictures += static_cast<uint64_t>(presents);
    if (presents == refreshes) {
        onTime += static_cast<uint64_t>(presents);
        m_run += static_cast<uint64_t>(presents);
        longest = std::max(longest, m_run);
        return;
    }
    // Where in the look it slipped is unknown: the pictures that fit count as on time, the run starts over.
    onTime += static_cast<uint64_t>(std::min(presents, refreshes));
    if (presents > refreshes) shared += static_cast<uint64_t>(presents - refreshes);
    else repeats += static_cast<uint64_t>(refreshes - presents);
    ++slips;
    m_run = 0;
}

void LandingCheck::Judge(double period, double nominal) {
    if (period > nominal) {
        ++periodLong;
        const double ratio = period / nominal, whole = std::round(ratio);
        if (whole >= 2 && std::fabs(ratio - whole) <= kWholeTolerance) ++periodWhole;
    } else {
        ++periodShort;
    }
}

void LandingCheck::PeriodGap() {
    if (m_pending > 0) Judge(m_pending, m_pendingNominal);
    m_pending = 0;
}

void LandingCheck::ObservePeriod(double period, double nominal) {
    if (!(period > 0)) return;
    periodMin = periodSamples ? std::min(periodMin, period) : period;
    periodMax = periodSamples ? std::max(periodMax, period) : period;
    ++periodSamples;
    if (!(nominal > 0)) { PeriodGap(); return; }
    const double tolerance = kPeriodTolerance * nominal;
    const bool off = std::fabs(period - nominal) > tolerance;
    if (off) ++periodOff;
    if (m_pending > 0) {
        // The sample before was off: with this one it makes two periods (its time stamp was off), or it was real.
        if (std::fabs(m_pending + period - 2.0 * nominal) <= tolerance) { ++periodNoise; m_pending = 0; return; }
        Judge(m_pending, m_pendingNominal);
        m_pending = 0;
    }
    if (off) { m_pending = period; m_pendingNominal = nominal; }
}

void LandingCheck::ObserveScreen(double delay) {
    screenMin = screenSamples ? std::min(screenMin, delay) : delay;
    screenMax = screenSamples ? std::max(screenMax, delay) : delay;
    screenSum += delay;
    ++screenSamples;
}

void LandingCheck::ObserveAge(double age) {
    ageMin = ageSamples ? std::min(ageMin, age) : age;
    ageMax = ageSamples ? std::max(ageMax, age) : age;
    ageSum += age;
    ++ageSamples;
}

void PresentLead::Reset(double oneMs) {
    *this = PresentLead{};
    m_ms = oneMs > 0 ? oneMs : 1;
    lead = kStartMs * m_ms;
    m_floor = kMinMs * m_ms;
}

double PresentLead::Offset(double period) const {
    return period > lead ? period - lead : 0.0;
}

void PresentLead::Landed(bool late, double period) {
    if (late) {
        const double most = std::max(kMinMs * m_ms, std::min(kMaxMs * m_ms, period > 0 ? period * kMaxShare : kMaxMs * m_ms));
        // Never shorter for a late picture (the start lead can be above the cap).
        m_floor = std::max(m_floor, std::min(lead + kMarginMs * m_ms, most));
        lead = std::max(lead, std::min(lead + kBackOffMs * m_ms, most));
        ++lates;
        m_clean = m_sinceLate = 0;
        return;
    }
    if (m_sinceLate < kFloorHold) ++m_sinceLate;
    if (++m_clean < kCleanToStep) return;
    m_clean = 0;
    if (m_sinceLate >= kFloorHold) m_floor = std::max(m_floor - kStepMs * m_ms, kMinMs * m_ms);
    lead = std::max(lead - kStepMs * m_ms, m_floor);
}

void SteadyPace::Handed(double at) {
    m_handed = at;
    if (m_next == Go::AtOnce) {
        m_from = at;
        m_next = Go::ByClock;
    } else {
        m_next = Go::BySignal;
    }
}

double SteadyPace::Next(double now, double period, double offset, double drawing) {
    // Both need the same time to be drawn, so it doesn't matter here.
    if (m_next == Go::ByClock) return m_handed + offset;
    // A picture that waited for a signal and went up at once makes it a refresh and `offset` to the next one;
    // one that went out at once itself, a refresh and the time to draw it.
    const bool late = m_from > 0 && now - m_from > period + 0.65 * offset;
    m_from = now;
    if (!late) return now + offset - drawing;
    m_next = Go::AtOnce;
    return now;
}

RefreshPlan DisplayPacedMotion::BeginRefresh(double wake, double refreshTicks, int missedBefore, uint64_t completedFence) {
    ++refreshes;
    if (refreshTicks > 0) m_refresh = refreshTicks;
    // The thread wakes a little late each time, now and then a lot. The game is
    // timed against the wake times without those delays: their lower edge, which
    // follows a real shift (a missed refresh, a deeper queue) at once when it is
    // earlier or more than a refresh later, and slowly otherwise.
    if (refreshes == 1) m_wakeFloor = wake;
    else {
        m_wakeFloor += m_refresh;
        const double late = wake - m_wakeFloor;
        if (late < 0) m_wakeFloor = wake;
        else if (late > 1.5 * m_refresh) m_wakeFloor += std::floor(late / m_refresh + 0.5) * m_refresh;
        else m_wakeFloor += late * 0.01;
    }
    m_health.Update(wake, missedBefore);
    const ScanCadence::Step step = m_cadence.Next();
    RefreshPlan plan;
    plan.newCycle = step.newCycle;
    plan.windowStart = step.windowStart;
    if (step.newCycle) {
        const bool had = m_queue.HasFrame();
        plan.latched = m_queue.Latch(completedFence);
        const double stepTicks = kMarginStepMs * m_second / 1000.0;
        if (!plan.latched && had && m_lastGated) {
            // The game was held for this cycle and its frame still isn't here: hold it a little less next time.
            m_marginExtra = std::min(m_marginExtra + stepTicks, kMarginMaxExtraMs * m_second / 1000.0);
            m_cleanSince = wake;
        } else if (m_marginExtra > 0 && wake - m_cleanSince > 10.0 * m_second) {
            m_marginExtra = std::max(0.0, m_marginExtra - stepTicks * 0.5);
            m_cleanSince = wake;
        }
        margin = kBaseMarginMs * m_second / 1000.0 + m_marginExtra;
        m_haveAnchor = true;
        m_anchorWake = m_wakeFloor;
        m_anchorWindowStart = step.windowStart;
    }
    plan.show = m_queue.HasFrame();
    plan.hold = m_health.hold;
    plan.queueDepth = m_health.depth;
    for (int i = 0; i < 3; ++i) plan.slots[i] = m_queue.Shown()[i];
    return plan;
}

} // namespace spikebuster::core
