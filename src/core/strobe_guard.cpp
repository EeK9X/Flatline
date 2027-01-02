#include "core/strobe_guard.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

void StrobeGuard::Reset(double oneSecond) {
    *this = StrobeGuard{};
    m_second = oneSecond > 0 ? oneSecond : 1;
}

void StrobeGuard::Restart() {
    m_checking = std::max(0.0, m_checking - m_clean);   // Leaving the game isn't the display's fault.
    m_proven = m_have = false;
    m_clean = m_suspect = m_newAt = 0;
    m_lookedAt = m_blind = m_inSecond = 0;
    m_faultsBefore = faults;
    m_badSeconds = 0;
    m_settled = 0;
}

void StrobeGuard::TryAgain() {
    m_hopeless = false;
    m_checking = 0;
    Restart();
}

void StrobeGuard::Fault(StrobeFault what) {
    ++faults;
    last = what;
    if (m_proven) ++failures;
    m_proven = false;
    m_clean = m_suspect = 0;
}

void StrobeGuard::Look(const DisplayLook& look, double period) {
    Check(look, period);
    Patience(look.now, !look.timed);
}

// Is there still hope? Only while the proof runs: once it stands, a miss decides.
void StrobeGuard::Patience(double now, bool blind) {
    const double passed = m_lookedAt > 0 ? std::clamp(now - m_lookedAt, 0.0, 0.5 * m_second) : 0;
    m_lookedAt = now;
    if (m_proven || GaveUp()) {
        m_checking = 0;
        m_blind = m_inSecond = 0;
        m_faultsBefore = faults;
        m_badSeconds = 0;
        return;
    }
    m_checking += passed;
    m_settled += passed;
    m_blind = blind && m_settled >= kSettleSeconds * m_second ? m_blind + passed : 0;
    m_inSecond += passed;
    if (m_inSecond >= m_second) {
        const uint64_t failed = faults - m_faultsBefore;
        if (!failed || m_settled < kSettleSeconds * m_second) m_badSeconds = 0;
        else m_badSeconds = std::max(0, m_badSeconds + (failed >= kBadFaults ? 1 : -1));
        m_faultsBefore = faults;
        m_inSecond = 0;
    }
    m_hopeless = m_badSeconds >= kBadSeconds || m_blind >= kBlindSeconds * m_second ||
                 m_checking >= std::max(kLeastPatience, kPatience * ProofNeeded()) * m_second;
}

void StrobeGuard::Check(const DisplayLook& look, double period) {
    if (!look.timed || !(period > 0)) {
        // Without numbers nothing is proven, and a proof that stood is at most a few refreshes old.
        if (!m_have || look.now - m_newAt > kBlindRefreshes * period) {
            if (m_proven || last != StrobeFault::NoTiming) Fault(StrobeFault::NoTiming);
            m_have = false;
            m_clean = 0;
        }
        return;
    }
    const DisplayLook before = m_seen;
    const bool had = m_have;
    m_seen = look;
    m_have = true;
    const auto behind = static_cast<int32_t>(look.syncRefresh - look.shownRefresh);
    const int32_t behindBefore = m_behind;
    m_behind = behind;
    if (!had) { m_newAt = look.now; m_suspect = 0; return; }

    const auto pictures = static_cast<int32_t>(look.shownPicture - before.shownPicture);
    const auto refreshes = static_cast<int32_t>(look.shownRefresh - before.shownRefresh);
    const auto syncs = static_cast<int32_t>(look.syncRefresh - before.syncRefresh);
    const double took = look.syncTime - before.syncTime;
    if (pictures < 0 || refreshes < 0 || syncs < 0 || took < 0) { Fault(StrobeFault::NoTiming); return; }   // The counters started over.

    if (pictures > 0) m_newAt = look.now;
    // A repeat and a lost picture right after it add up to two pictures on two
    // refreshes, which looks fine: only the refresh without a new one gives it away.
    if (behind > behindBefore) { Fault(look.now - m_newAt > kBlindRefreshes * period ? StrobeFault::Stalled : StrobeFault::Repeat); return; }
    if (pictures > 0) {
        if (pictures != refreshes) { Fault(pictures < refreshes ? StrobeFault::Repeat : StrobeFault::Lost); return; }
    } else if (look.now - m_newAt > kBlindRefreshes * period) {
        Fault(StrobeFault::Stalled);
        return;
    }

    if (syncs > 0 || took > 0) {
        const double off = took - syncs * period, tolerance = kPeriodTolerance * period;
        if (m_suspect != 0) {
            // A late time stamp makes one refresh look long and the next short by the same amount. A real one isn't made up for.
            const bool noise = std::fabs(m_suspect + off) <= tolerance;
            m_suspect = 0;
            if (!noise) { Fault(StrobeFault::Period); return; }
        } else if (std::fabs(off) > 0.5 * period) {
            Fault(StrobeFault::Period);
            return;
        } else if (std::fabs(off) > tolerance) {
            m_suspect = off;
        }
    }
    m_clean += took;
    if (!m_proven && !GaveUp() && m_suspect == 0 && m_clean >= ProofNeeded() * m_second) {
        m_proven = true;
        ++proofs;
    }
}

void StrobeEase::Next(bool strobe, bool newCycle, double ratio, double seconds, bool wholeScreen) {
    if (strobe) {
        level = 1;
        if (newCycle || depth <= 0) {
            depth = std::min(1.0, depth + ratio * seconds / kFadeSeconds);
            m_off = 0.5 * depth * (ratio - 1.0);   // From as far under the middle, by the lit picture.
        } else {
            m_off -= depth;
        }
        if (!wholeScreen) m_off = 0;
        return;
    }
    depth = 0;
    level = std::clamp(1.0 - m_off, 0.0, 2.0);
    m_off += level - 1.0;
}

} // namespace spikebuster::core
