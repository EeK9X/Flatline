#include "core/motion.h"
#include "core/strobe_guard.h"
#include "core/text.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace spikebuster::core {

bool MotionOffers120(double refreshHz, bool displayHas120) {
    if (!displayHas120 || !(refreshHz > 125.0) || refreshHz > 1000.0) return false;
    const double ratio = refreshHz / 60.0;
    return std::fabs(ratio - std::round(ratio)) >= std::round(ratio) * 0.03;
}

std::vector<MotionRate> MotionRates(MotionMode mode, double refreshHz, bool displayHas120) {
    std::vector<MotionRate> rates;
    if (mode == MotionMode::Steady || mode == MotionMode::Display) {
        if (refreshHz >= 48.0 && refreshHz <= 1000.0) rates.push_back({static_cast<int>(std::lround(refreshHz * 1000.0)), 1.0, false});
        return rates;
    }
    if (mode == MotionMode::Off || !(refreshHz >= 110.0) || refreshHz > 1000.0) return rates;
    auto add = [&](double ratio, bool fractional) {
        MotionRate r;
        r.ratio = ratio;
        r.fractional = fractional;
        r.contentMilliHz = static_cast<int>(std::lround(refreshHz / ratio * 1000.0));
        rates.push_back(r);
    };
    auto add120 = [&] {
        if (!MotionOffers120(refreshHz, displayHas120)) return;
        MotionRate r;
        r.ratio = 2.0;
        r.contentMilliHz = 60000;
        r.displayHz = kMotion120Hz;
        rates.push_back(r);
    };
    if (mode == MotionMode::Pulsar) { add(2.0, false); add120(); return rates; }
    for (int n = 2; n <= kMotionMaxRatio && refreshHz / n >= kMotionMinFlickerHz - 0.5; ++n) add(n, false);
    // 1.60: no rate with a fraction of a refresh per frame (60 fps at 144 Hz was
    // 2.4). Even with perfect timing the light of each scanline then swings
    // below the strobe's own rate (measured in tests/refresh_sim_tests.cpp), so
    // 60 fps games get two whole refreshes at 120 Hz instead (add120).
    add120();
    return rates;
}

MotionRate PickMotionRate(MotionMode mode, double refreshHz, int contentFps, int displayHz, bool displayHas120) {
    const auto rates = MotionRates(mode, refreshHz, displayHas120);
    if (rates.empty()) return {};
    if (displayHz == kMotion120Hz)
        for (const auto& r : rates) if (r.displayHz == kMotion120Hz) return r;
    if (contentFps <= 0) return rates.front();
    // The nearest rate offered. One of the display's own rates wins a tie; the
    // 120 Hz entry is taken when it is nearer (a 60 fps choice saved for the
    // 2.4-refresh rate that 1.60 no longer offers, or on another display).
    auto distance = [&](const MotionRate& r) { return std::abs(r.contentMilliHz - contentFps * 1000); };
    const MotionRate* best = nullptr;
    for (const auto& r : rates)
        if (r.displayHz == 0 && (!best || distance(r) < distance(*best))) best = &r;
    for (const auto& r : rates)
        if (r.displayHz != 0 && (!best || distance(r) < distance(*best))) best = &r;
    return *best;
}


std::wstring MotionHealthText(bool hold, uint64_t holds, uint64_t missed, bool selfPaced) {
    std::wstring text;
    if (hold)
        text += L" \u00B7 held steady: the display skipped refreshes, so Flatline shows the game evenly lit (no strobing) until it is safe again";
    else if (holds)
        text += L" \u00B7 held steady " + std::to_wstring(holds) + (holds == 1 ? L" time" : L" times");
    if (missed) text += L" \u00B7 display skipped " + std::to_wstring(missed) + (missed == 1 ? L" refresh" : L" refreshes");
    if (selfPaced && !hold) text += L" \u00B7 the game runs below this rate, so some frames show twice";
    return text;
}

namespace {
std::wstring Number(double value) {
    wchar_t text[32]{};
    if (std::fabs(value - std::round(value)) < 0.05) std::swprintf(text, 32, L"%d", static_cast<int>(std::lround(value)));
    else std::swprintf(text, 32, L"%.1f", value);
    return text;
}
// Milliseconds to the hundredth (refresh periods differ by less than a tenth).
std::wstring Ms(double value) {
    wchar_t text[32]{};
    std::swprintf(text, 32, L"%.2f", value);
    return text;
}
} // namespace

std::wstring MotionStateName(int32_t state) {
    switch (static_cast<MotionState>(state)) {
    case MotionState::Off: return L"off";
    case MotionState::Running: return L"showing";
    case MotionState::Paused: return L"ready, not showing";
    case MotionState::Unsupported: return L"not supported";
    case MotionState::Failed: return L"failed";
    case MotionState::Checking: return L"check only (the game's picture unchanged, nothing strobed)";
    }
    return L"unknown (" + std::to_wstring(state) + L")";
}

std::wstring MotionWaitText(int32_t wait) {
    switch (static_cast<MotionWait>(wait)) {
    case MotionWait::None: return L"";
    case MotionWait::Starting: return L"Flatline's presenter is starting";
    case MotionWait::OtherApp: return L"another app's window is in front";
    case MotionWait::OtherWindow: return L"another window of the game is in front, not the one it draws in";
    case MotionWait::NotDrawing: return L"the game drew no frame for half a second";
    case MotionWait::Hidden: return L"the game's window is hidden or minimized";
    case MotionWait::NoSize: return L"the game's window has no size";
    case MotionWait::FirstFrame: return L"the first copied frame has not shown yet";
    }
    return L"reason " + std::to_wstring(wait);
}

std::wstring MotionWaitsSeenText(uint32_t seen) {
    std::wstring text;
    for (int32_t wait = 1; wait < 32; ++wait) {
        if (!(seen & (1u << wait))) continue;
        if (!text.empty()) text += L"; ";
        text += MotionWaitText(wait);
    }
    return text;
}

std::wstring MotionStepText(int32_t step) {
    switch (static_cast<MotionStep>(step)) {
    case MotionStep::None: return L"";
    case MotionStep::Mode: return L"the mode";
    case MotionStep::Fullscreen: return L"exclusive fullscreen";
    case MotionStep::GameFormat: return L"the game's frame format";
    case MotionStep::GameDevice: return L"reading frames on the game's graphics device";
    case MotionStep::Thread: return L"starting Flatline's presenter";
    case MotionStep::OwnDevice: return L"the presenter's own graphics device";
    case MotionStep::OwnWindow: return L"the presenter's window";
    case MotionStep::SharedImages: return L"making the images shared with the game";
    case MotionStep::OpenImages: return L"opening the shared images on the game's device";
    case MotionStep::CopyFrame: return L"copying a game frame";
    case MotionStep::OwnSwapChain: return L"the presenter's swap chain";
    case MotionStep::PresentPicture: return L"showing a picture";
    }
    return L"step " + std::to_wstring(step);
}

std::wstring MotionHaveText(uint32_t have) {
    auto yes = [&](uint32_t bit) { return (have & bit) ? L"yes" : L"no"; };
    return std::wstring(L"shared images ") + yes(kMotionHaveImages) + L", own swap chain " + yes(kMotionHaveSwapChain) +
           L", game frame " + yes(kMotionHaveFrame) + L", copy finished " + yes(kMotionHaveCopy) +
           ((have & kMotionHaveFence) ? L" (shared fence)" : L" (no shared fence)");
}

std::wstring MotionReadyText(bool reasons, uint64_t gameFrames, uint32_t waitSeen) {
    std::wstring text = L"Ready. It shows while the game's window is in front and the game is drawing.";   // 1.85: one colon after "Status:" (EeK).
    if (!reasons) return text;
    if (gameFrames > 0) return text + L" In this game it has shown " + std::to_wstring(gameFrames) + (gameFrames == 1 ? L" frame so far." : L" frames so far.");
    text += L" It has not shown in this game yet.";
    // Reasons that are no surprise while Flatline's own window is in front say nothing.
    const uint32_t expected = (1u << static_cast<uint32_t>(MotionWait::Starting)) | (1u << static_cast<uint32_t>(MotionWait::OtherApp)) |
                              (1u << static_cast<uint32_t>(MotionWait::FirstFrame));
    const auto other = MotionWaitsSeenText(waitSeen & ~expected);
    if (!other.empty()) text += L" Seen so far: " + other + L".";
    return text;
}

MotionNotice MotionNoticeFor(int32_t state, int32_t told) {
    if (state == told) return MotionNotice::None;
    switch (static_cast<MotionState>(state)) {
    case MotionState::Running: return MotionNotice::Showing;
    case MotionState::Checking: return MotionNotice::Checking;
    case MotionState::Unsupported:
    case MotionState::Failed: return MotionNotice::CantRun;
    default: return MotionNotice::None;
    }
}

MotionOsdRow MotionOsdRowFor(MotionMode mode, int contentMilliHz, bool inGame, int32_t state, MotionStage stage) {
    if (mode == MotionMode::Off) return {};
    const std::wstring name = mode == MotionMode::CrtBeam ? L"CRT beam" : mode == MotionMode::Pulsar ? L"Pulsar-style" : mode == MotionMode::Steady ? L"Steady motion" : mode == MotionMode::Display ? L"Display strobing" : L"Black frames";
    if (contentMilliHz <= 0) return {name + L" · display too slow", MotionOsdTone::CantRun};
    if (!inGame) return {name + L" · starting", MotionOsdTone::Waiting};
    switch (static_cast<MotionState>(state)) {
    case MotionState::Running:
        if (MotionStrobes(mode) && stage != MotionStage::Strobing) {   // 1.98: the picture is still the game's own.
            if (stage == MotionStage::Checking) return {name + L" · checking", MotionOsdTone::Waiting};
            if (stage == MotionStage::Starting) return {name + L" · starting", MotionOsdTone::Waiting};
            return {name + L" · off here", MotionOsdTone::CantRun};
        }
        return {name + (MotionStrobes(mode) ? L" · " + Number(contentMilliHz / 1000.0) + L" fps" : std::wstring(L" · on")), MotionOsdTone::Showing};
    case MotionState::Checking: return {name + L" · check only", MotionOsdTone::Showing};   // 1.64: measuring, the picture unchanged.
    case MotionState::Unsupported:
    case MotionState::Failed: return {name + L" · can't run", MotionOsdTone::CantRun};
    default: return {name + L" · not showing", MotionOsdTone::Waiting};
    }
}

namespace {
std::wstring Hex(int32_t code) {
    wchar_t text[16]{};
    std::swprintf(text, std::size(text), L"0x%08X", static_cast<unsigned>(code));
    return text;
}
} // namespace

std::wstring MotionLockVerdict(bool locked, uint64_t pictures, uint64_t fast, uint64_t statPresents, uint64_t statRefreshes) {
    if (!pictures) return L"nothing measured yet";
    // More than one picture in a hundred not held is no stray catch-up after a missed refresh.
    if (fast * 100 > pictures) return L"NOT locked: the display did not hold " + std::to_wstring(fast) + L" of " + std::to_wstring(pictures) + L" pictures";
    if (statRefreshes > 0 && statPresents * 100 > statRefreshes * 101)
        return L"NOT locked: the display counted " + std::to_wstring(statPresents) + L" presents on " + std::to_wstring(statRefreshes) + L" refreshes";
    return locked ? L"proven: one picture per refresh" : L"not proven yet";
}

std::wstring MotionLockTallyText(uint64_t landPictures, uint64_t slips, uint64_t longest, double hz) {
    if (!landPictures || hz <= 0) return {};
    const auto span = [&](uint64_t pictures) {
        const double seconds = static_cast<double>(pictures) / hz;
        return seconds < 90 ? Number(std::round(seconds)) + L" s" : Number(std::round(seconds / 60)) + L" min";
    };
    std::wstring text = L"So far in this game: " + (slips ? std::to_wstring(slips) + (slips == 1 ? L" slip" : L" slips") : std::wstring(L"no slips")) +
                        L" in " + span(landPictures);
    if (slips) text += L"; the longest clean stretch was " + span(std::min(longest, landPictures));
    return text + L".";
}

MotionStage MotionStageOf(const MotionProof& p) {
    if (p.checkOnly) return MotionStage::NotAllowed;
    if (p.strobing) return MotionStage::Strobing;
    if (p.state == StrobeProof::GaveUp) return MotionStage::GaveUp;
    if (p.state == StrobeProof::Proven) return p.standby ? MotionStage::Starting : MotionStage::NoStandby;
    return p.last == StrobeFault::NoTiming && !p.clean ? MotionStage::NoTiming : MotionStage::Checking;
}

std::wstring MotionStageText(MotionStage stage, const MotionProof& p, bool anyRate, const std::wstring& tally) {
    const std::wstring stays = anyRate ? L"The picture stays at its normal brightness, with movement as in Steady motion." : L"The picture stays as the game draws it.";
    std::wstring text;
    switch (stage) {
    case MotionStage::Checking:
        text = p.failures ? L"Stopped: your display missed a refresh, which would have flickered. Checking again while you play: "
                          : L"Checking your display while you play: ";
        text += std::to_wstring(p.clean) + L" of " + std::to_wstring(p.needed) + L" seconds without a miss. After that it starts by itself. " + stays;
        break;
    case MotionStage::Starting: return L"The check has passed. It starts now.";
    case MotionStage::NoTiming: text = L"Not possible on this display: it doesn't report when it shows each picture, so Flatline can't check that it is safe. " + stays; break;
    case MotionStage::NoStandby: text = L"Not possible on this display: Flatline can't keep a normal picture ready behind each one, in case the PC stops for a moment. " + stays; break;
    case MotionStage::GaveUp: text = L"Off until the game restarts: your display missed a refresh three times. " + stays; break;
    default: return {};
    }
    return tally.empty() ? text : text + L" " + tally;
}

std::wstring MotionCheckStatusText(bool locked, uint64_t pictures, uint64_t fast, uint64_t statPresents, uint64_t statRefreshes, const std::wstring& tally) {
    std::wstring text = L"Check only. Flatline shows the game's picture unchanged and measures whether the display takes one picture per refresh, "
                        L"while you play. Nothing is darkened until you accept the flicker warning: pick Off, then the mode again.";
    if (!tally.empty()) return text + L" " + tally;
    return text + L" Lock: " + MotionLockVerdict(locked, pictures, fast, statPresents, statRefreshes) + L".";
}

std::wstring PresentModeVrrText(const std::wstring& ownModel, const std::wstring& gameModel) {
    // 1.77: an independent flip is what G-SYNC's "full screen only" takes over.
    const auto flip = [](const std::wstring& model) { return model.find(L"Independent Flip") != std::wstring::npos; };
    if (flip(ownModel)) return L". G-SYNC can set the refresh of Flatline's window";
    // 1.78: the 1.77 report: Flatline's window composed, the game below by independent flip, G-SYNC followed the game.
    if (flip(gameModel)) return L". G-SYNC can set the refresh through the game's own picture below Flatline's window";
    if (ownModel.find(L"Composed") != std::wstring::npos) return L". Windows composes Flatline's window and the game is hidden, so G-SYNC for full screen only can't set the refresh";
    return {};
}

std::wstring MotionLatencyText(const MotionReport& r) {
    std::wstring out = L"Latency: game frame to screen ";
    if (r.ageSamples) {
        out += Ms(r.ageMinMicros / 1000.0) + L" to " + Ms(r.ageMaxMicros / 1000.0) + L" ms, average " + Ms(r.ageAvgMicros / 1000.0) +
               L" ms (" + std::to_wstring(r.ageSamples) + L" frames)";
    } else {
        out += L"not reported";
    }
    out += L"; Flatline hands each picture over ";
    if (r.leadMicros > 0) {
        out += Ms(r.leadMicros / 1000.0) + L" ms before the refresh (made earlier " + std::to_wstring(r.leadLates) +
               (r.leadLates == 1 ? L" time" : L" times") + L" after a late picture)";
    } else {
        out += L"right after the refresh";
    }
    return out;
}

std::wstring MotionProofText(const MotionReport& r) {
    std::wstring out = L"Proof that strobing would be safe here: ";
    switch (static_cast<StrobeProof>(r.proofState)) {
        case StrobeProof::Proven: out += L"stands, " + std::to_wstring(r.proofClean) + L" s without a miss"; break;
        case StrobeProof::GaveUp: out += L"given up until the game restarts"; break;
        default: out += std::to_wstring(r.proofClean) + L" of " + std::to_wstring(r.proofNeeded) + L" s without a miss"; break;
    }
    out += L"; reached " + std::to_wstring(r.proofs) + (r.proofs == 1 ? L" time" : L" times") + L", then lost " + std::to_wstring(r.proofFailures);
    switch (static_cast<StrobeFault>(r.proofLast)) {
        case StrobeFault::None: break;
        case StrobeFault::NoTiming: out += L"; last miss: the display reported no timing"; break;
        case StrobeFault::Repeat: out += L"; last miss: a refresh without a new picture"; break;
        case StrobeFault::Lost: out += L"; last miss: a picture that was never shown"; break;
        case StrobeFault::Period: out += L"; last miss: a longer or shorter refresh"; break;
        case StrobeFault::Stalled: out += L"; last miss: no new picture for several refreshes"; break;
    }
    return out + (r.standby ? L"; a steady picture waits behind each one" : L"; no steady picture in waiting");
}

double MotionPicturesPerSecond(uint64_t pictures, uint64_t millis, double refreshHz) {
    return pictures && millis ? static_cast<double>(pictures) * 1000.0 / static_cast<double>(millis) : refreshHz;
}

std::wstring MotionBlinkText(const MotionReport& r) {
    const uint64_t blinks = r.landSlips + r.periodLong + r.periodShort;
    const double rate = MotionPicturesPerSecond(r.landPictures, r.landMillis, r.refreshHz), seconds = rate > 0 ? static_cast<double>(r.landPictures) / rate : 0;
    std::wstring out = L"If strobing had run: ";
    if (!r.landPictures) return out + L"nothing measured yet";
    out += blinks ? L"about " + std::to_wstring(blinks) + (blinks == 1 ? L" blink" : L" blinks") : std::wstring(L"no blinks");
    out += L" in " + Number(std::round(seconds)) + L" s while Flatline's window was up";
    if (blinks && seconds > 0) out += L" (one every " + Number(seconds / static_cast<double>(blinks)) + L" s)";
    out += L"; slips " + std::to_wstring(r.landSlips) + L", refreshes really longer or shorter " + std::to_wstring(r.periodLong + r.periodShort);
    return out;
}

std::wstring SteadyCostText(uint32_t compareMicros, uint32_t showMicros) {
    if (!compareMicros && !showMicros) return {};
    return L"It takes the graphics card " + Ms(compareMicros / 1000.0) + L" ms per game frame and " + Ms(showMicros / 1000.0) + L" ms per refresh.";
}

std::wstring MotionReportText(const MotionReport& r) {
    std::wstring out = L"Motion clarity (experimental): setting ";
    out += r.setting ? L"on" : L"off";
    if (!r.game) return out + L", no game\n";
    out += L", this game: " + (r.choice.empty() ? std::wstring(L"off") : r.choice);
    if (!r.display.empty()) out += L", display " + r.display;
    if (!r.loaded) return out + L", Flatline's limiter is not in the game\n";
    out += L", state: " + MotionStateName(r.state);
    if (r.error) out += L" (" + Hex(r.error) + L")";
    out += L"\n";
    if (r.dllVersion < kMotionPresenterDll) return out + L"  The game runs an older Flatline limiter (" + std::to_wstring(r.dllVersion) + L"): restart the game.\n";
    const bool reasons = r.dllVersion >= kMotionReasonsDll;
    if (reasons) {
        const auto wait = MotionWaitText(r.wait);
        const auto seen = MotionWaitsSeenText(r.waitSeen);
        // The reason of the moment only while it is ready: after a failure the last one would mislead.
        out += L"  ";
        if (r.state == static_cast<int32_t>(MotionState::Paused) && !wait.empty()) out += L"Not showing now because: " + wait + L". ";
        out += L"Reasons seen in this run: " + (seen.empty() ? std::wstring(L"none") : seen) + L"\n";
        const auto step = MotionStepText(r.step);
        out += L"  Setup: " + (step.empty() ? std::wstring(L"no step failed") : L"failed at " + step + L" (" + Hex(r.stepError) + L")") +
               L". For a first picture: " + MotionHaveText(r.have) + L"\n";
    }
    out += L"  Window shown " + (reasons ? std::to_wstring(r.shows) + L" times" : std::wstring(L"unknown")) +
           L", frames handed over " + (reasons ? std::to_wstring(r.submits) : std::wstring(L"unknown")) +
           L", pictures " + std::to_wstring(r.pictures) + L", game frames " + std::to_wstring(r.frames) +
           L", shown again " + std::to_wstring(r.late) + L", never shown " + std::to_wstring(r.dropped) +
           L", display skipped " + std::to_wstring(r.missed) + L", held steady " + std::to_wstring(r.holds) + (r.hold ? L" (now)" : L"") + L"\n";
    out += L"  " + (r.api.empty() ? std::wstring(L"No graphics type seen") : r.api) + L", refresh " + Number(r.refreshHz) + L" Hz, " + Number(r.ratio) + L" refreshes each, display timing " +
           (r.timed ? L"reported" : L"not reported") + L", last hold-back " + Number(r.gateMicros / 1000.0) + L" ms" +
           (r.selfPaced ? L", the game sets its own pace" : L"") + L"\n";
    if (r.steady && r.dllVersion >= kMotionSteadyDll) {
        const auto cost = SteadyCostText(r.steadyCompareMicros, r.steadyShowMicros);
        out += L"  Steady motion: " + std::to_wstring(r.steadyAdvanced) + L" pictures moved on to their refresh, " + std::to_wstring(r.steadyRepeats) +
               L" game frames that were the one before again, " + std::to_wstring(r.steadyCuts) + (r.dllVersion < kMotionPaceDll ? std::wstring(L" shown as they were (a cut, a menu or a hitch).")
                    : L" shown as they were (a cut or a flash) and " + std::to_wstring(r.steadyTorn) + L" after a hitch, " + std::to_wstring(r.steadyLate) + L" pictures too late for their refresh.") + (cost.empty() ? L"" : L" " + cost) + L"\n";
    }
    if (r.dllVersion >= kMotionLockDll) {
        // 1.64: the proof that nothing may strobe without.
        out += L"  Lock check: " + (r.steady ? std::wstring(L"not made, steady motion sets its own pace") : MotionLockVerdict(r.locked, r.pictures, r.fast, r.statPresents, r.statRefreshes)) +
               L". Strobing in this game: " + (r.steady ? L"none, steady motion darkens nothing" : r.checkOnly ? L"off (check only, the picture is shown unchanged)" : L"only while the proof below stands") + L"\n";
        out += L"  Pictures the display did not hold: " + std::to_wstring(r.fast) + L" of " + std::to_wstring(r.pictures) +
               L"; the display's own count: " + (r.statRefreshes ? std::to_wstring(r.statPresents) + L" presents on " + std::to_wstring(r.statRefreshes) + L" refreshes" : std::wstring(L"none")) +
               L"; Flatline waited for the refresh itself " + std::to_wstring(r.ownWaits) + L" times (" + std::to_wstring(r.vblankWaits) + L" by the display's vblank signal)" +
               (r.ownPace ? L" and now does so for every picture" : L"") + L"\n";
        out += L"  A picture's turn takes " + Number(r.turnMicros / 1000.0) + L" ms of the " + (r.refreshHz > 0 ? Number(1000.0 / r.refreshHz) : std::wstring(L"?")) +
               L" ms refresh; proof lost " + std::to_wstring(r.lockLosses) + L" times; present results other than success: " + std::to_wstring(r.presentStatusCount) +
               (r.presentStatusCount ? L" (last " + Hex(r.presentStatus) + L")" : std::wstring()) + L"\n";
    }
    if (r.dllVersion >= kMotionLandingDll) {
        // 1.68: picture by picture, by the display's own count. Each slip would be a blink when strobing.
        const double rate = MotionPicturesPerSecond(r.landPictures, r.landMillis, r.refreshHz), seconds = rate > 0 ? static_cast<double>(r.landPictures) / rate : 0;
        out += L"  Landing, by the display's own count: " + std::to_wstring(r.landOnTime) + L" of " + std::to_wstring(r.landPictures) +
               L" pictures on the refresh right after the one before; " + std::to_wstring(r.landShared) + L" shared a refresh with another; " +
               std::to_wstring(r.landRepeats) + L" refreshes showed the picture before again; " + std::to_wstring(r.landSlips) +
               L" slips in about " + Number(std::round(seconds)) + L" s (each would be a blink when strobing); longest clean stretch " +
               std::to_wstring(r.landLongest) + L" pictures" + (rate > 0 ? L" (" + Number(static_cast<double>(r.landLongest) / rate) + L" s)" : std::wstring()) +
               (r.landMillis ? L"; " + Number(rate) + L" pictures a second" : std::wstring()) + L"\n";
        out += L"  Refresh period by the display's vblank times: ";
        if (r.periodSamples) {
            out += Ms(r.periodMinNanos / 1e6) + L" to " + Ms(r.periodMaxNanos / 1e6) + L" ms over " + std::to_wstring(r.periodSamples) + L" refreshes, " +
                   std::to_wstring(r.periodOff) + L" more than 2% off";
            if (r.dllVersion >= kMotionPeriodDll) {
                // 1.72: a late time stamp makes one refresh look long and the next short; only the rest are real.
                const uint64_t real = r.periodLong + r.periodShort;
                out += L": " + std::to_wstring(r.periodNoise) + L" pairs were noise in the time stamps, " + std::to_wstring(r.periodLong) +
                       L" refreshes really took longer";
                if (r.dllVersion >= kMotionWholeDll) {
                    // 1.75: a whole number of refreshes is a refresh left out at a fixed rate; anything in between is a refresh of another length.
                    const uint64_t between = real - std::min(real, r.periodWhole);
                    out += L" (" + std::to_wstring(r.periodWhole) + L" of them 2 or more whole refreshes)";
                    out += L", " + std::to_wstring(r.periodShort) + L" shorter (" +
                           // The larger of the two names the cause; either one, once in a thousand refreshes, would blink when strobing.
                           (std::max(between, r.periodWhole) * 1000 <= r.periodSamples ? L"steady: fixed refresh)"
                            : between > r.periodWhole ? L"varies: G-SYNC or VRR sets the refresh)"
                                                      : L"fixed, but refreshes were left out: Windows or the display skipped them)");
                } else {
                    out += L", " + std::to_wstring(r.periodShort) + L" shorter (" +
                           (real * 1000 > r.periodSamples ? L"varies: G-SYNC or VRR sets the refresh)" : L"steady: fixed refresh)");
                }
            } else {
                out += std::wstring(L" (") + (r.periodOff * 100 > r.periodSamples ? L"varies: G-SYNC or VRR sets the refresh)" : L"steady: fixed refresh)");
            }
        } else {
            out += L"not reported";
        }
        out += L"; present call to screen: ";
        if (r.screenSamples) {
            out += Ms(r.screenMinMicros / 1000.0) + L" to " + Ms(r.screenMaxMicros / 1000.0) + L" ms, average " + Ms(r.screenAvgMicros / 1000.0) +
                   L" ms (" + std::to_wstring(r.screenSamples) + L" pictures)";
        } else {
            out += L"not reported";
        }
        out += L"\n";
        if (r.dllVersion >= kMotionPeriodDll) out += L"  " + MotionBlinkText(r) + L"\n";
        if (r.dllVersion >= kMotionLatchDll) out += L"  " + MotionLatencyText(r) + L"\n";
        if (r.dllVersion >= kMotionProofDll) out += L"  " + MotionProofText(r) + L"\n";
        // 1.75: G-SYNC can only change the refresh of a window shown by independent flip.
        if (!r.ownModel.empty() || !r.gameModel.empty())
            out += L"  How Windows shows the pictures: Flatline's window " + (r.ownModel.empty() ? std::wstring(L"not seen") : r.ownModel) +
                   L"; the game's own " + (r.gameModel.empty() ? std::wstring(L"not seen") : r.gameModel) + PresentModeVrrText(r.ownModel, r.gameModel) + L"\n";
    }
    if (!r.driver.empty()) out += L"  " + r.driver + L"\n";
    if (!r.fixedRefresh.empty()) out += L"  " + r.fixedRefresh + L"\n";
    return out;
}

std::wstring MotionDriverText(bool nvidia, bool on, bool fixed, bool byMotion, bool needsRestart, const std::wstring& exe) {
    if (!nvidia) return L"";
    const std::wstring where = L" in the NVIDIA driver (Monitor Technology: Fixed Refresh, in the profile for " + exe + L")";
    if (fixed && byMotion)
        return L"NVIDIA driver: Flatline turned G-SYNC off for this game" + where + L". Turning motion clarity off for this game puts it back." +
               (needsRestart ? L" Restart the game once so it applies." : L"");
    if (fixed) return L"NVIDIA driver: G-SYNC is off for this game" + where + L", from G-SYNC > Apps that flicker.";
    if (on) return L"NVIDIA driver: G-SYNC is still on for this game (it was unchecked in G-SYNC > Apps that flicker), so the display may change its refresh. "
                   L"Turn motion clarity off and on again to turn G-SYNC off for it.";
    return L"NVIDIA driver: nothing changed for this game. When you turn motion clarity on, Flatline turns G-SYNC off for it" + where +
           L", and puts it back when you turn it off.";
}

std::wstring MotionGamesText(const std::vector<std::pair<std::wstring, std::wstring>>& gameAndMode) {
    auto sorted = gameAndMode;
    std::sort(sorted.begin(), sorted.end());
    std::wstring out;
    for (const auto& [game, mode] : sorted) out += (out.empty() ? L"" : L", ") + game + L" (" + mode + L")";
    return out.empty() ? L"none" : out;
}

std::vector<std::wstring> MotionFixedToUndo(const std::wstring& listed, const std::vector<std::wstring>& fixed) {
    std::vector<std::wstring> undo;
    for (const auto& exe : SplitList(listed))
        if (std::find(fixed.begin(), fixed.end(), exe) != fixed.end()) undo.push_back(exe);
    return undo;
}

std::wstring MotionFixedRefreshText(bool nvidia, bool fixed, bool byMotion, int64_t gsyncAppAtStart) {
    if (!nvidia) return L"Fixed refresh: not set (needs an NVIDIA graphics card and driver)";
    if (!fixed) return L"Fixed refresh: not set in this game's NVIDIA profile, so G-SYNC can set the refresh. Turn motion clarity off and on for this game to set it";
    std::wstring out = byMotion ? L"Fixed refresh: set in this game's NVIDIA profile for motion clarity"
                                : L"Fixed refresh: set in this game's NVIDIA profile (from Apps that flicker)";
    if (MotionNeedsGameRestart(gsyncAppAtStart, fixed)) out += L"; the game started before that, so G-SYNC runs until it is restarted";
    else if (gsyncAppAtStart == 4) out += L"; on since the game started";   // VRR_APP_OVERRIDE: Fixed Refresh.
    return out;
}

namespace {
std::wstring FromText(int32_t from) {
    switch (static_cast<DriverSettingFrom>(from)) {
    case DriverSettingFrom::GameProfile: return L"this game's profile";
    case DriverSettingFrom::Global: return L"global settings";
    case DriverSettingFrom::Base: return L"base profile";
    case DriverSettingFrom::NvidiaProfile: return L"NVIDIA's own value in this game's profile";
    default: return L"driver default";
    }
}
} // namespace

std::wstring DriverSyncText(const DriverSync& d) {
    if (d.vsync < 0 && d.gsyncApp < 0 && d.gsyncGlobal < 0) return L"";
    std::wstring out = L"NVIDIA settings for this game (read when it started): ";
    std::wstring meaning;
    out += L"Vertical sync ";
    switch (d.vsync) {
    case -1: out += L"not read"; break;
    case kNvVsyncApp: out += L"Use the 3D application setting"; break;
    case kNvVsyncOff: out += L"Off"; meaning = L"Vertical sync Off lets every present through at once, without waiting for the refresh."; break;
    case kNvVsyncOn: out += L"On"; break;
    case kNvVsyncFast: out += L"Fast"; meaning = L"Vertical sync Fast lets every present through at once and shows the newest picture at each refresh."; break;
    case kNvVsyncHalf: out += L"1/2 refresh rate"; break;
    case kNvVsyncThird: out += L"1/3 refresh rate"; break;
    case kNvVsyncQuarter: out += L"1/4 refresh rate"; break;
    default: out += L"unknown value " + Hex(static_cast<int32_t>(d.vsync)); break;
    }
    if (d.vsync >= 0) out += L" (" + FromText(d.vsyncFrom) + L")";
    out += L"; Monitor Technology ";
    switch (d.gsyncApp) {
    case -1: out += L"not read"; break;
    case 0: out += L"G-SYNC allowed"; break;
    case 1: out += L"G-SYNC off"; break;
    case 2: out += L"G-SYNC not allowed"; break;
    case 3: out += L"ULMB"; break;
    case 4: out += L"Fixed Refresh"; break;
    default: out += L"unknown value " + std::to_wstring(d.gsyncApp); break;
    }
    if (d.gsyncApp >= 0) out += L" (" + FromText(d.gsyncAppFrom) + L")";
    out += L"; G-SYNC on for ";
    switch (d.gsyncGlobal) {
    case -1: out += L"(not read)"; break;
    case 0: out += L"nothing (off)"; break;
    case 1: out += L"full screen only"; break;
    case 2: out += L"full screen and windowed"; break;
    default: out += L"unknown value " + std::to_wstring(d.gsyncGlobal); break;
    }
    if (d.gsyncGlobal >= 0) out += L" (" + FromText(d.gsyncGlobalFrom) + L")";
    out += L".";
    // G-SYNC can run in a borderless or windowed game: refreshes then follow the presents.
    if (d.gsyncGlobal == 2 && (d.gsyncApp == 0 || d.gsyncApp < 0)) meaning += std::wstring(meaning.empty() ? L"" : L" ") + L"G-SYNC can run in this game's window: the display may refresh when a picture comes instead of at a steady rate.";
    if (!meaning.empty()) out += L" " + meaning;
    return out;
}

std::wstring MotionRateLabel(MotionMode mode, const MotionRate& rate) {
    if (rate.contentMilliHz <= 0) return L"";
    if (mode == MotionMode::Steady || mode == MotionMode::Display) return Number(rate.contentMilliHz / 1000.0) + L" pictures a second";
    const std::wstring fps = Number(rate.contentMilliHz / 1000.0) + L" fps";
    if (rate.displayHz > 0) return (mode == MotionMode::Pulsar ? L"Up to " + fps : fps) + L" · display at " + std::to_wstring(rate.displayHz) + L" Hz";
    if (mode == MotionMode::Pulsar) return L"Up to " + fps;
    return fps + L" · " + Number(rate.ratio) + L" refreshes each";
}

double MotionRatio(double refreshHz, double contentHz, bool integerOnly) {
    if (!(refreshHz > 0) || !(contentHz > 0)) return 2.0;
    double ratio = refreshHz / contentHz;
    const double whole = std::round(ratio);
    if (integerOnly || std::fabs(ratio - whole) < whole * 0.03) ratio = whole;
    return std::clamp(ratio, 2.0, static_cast<double>(kMotionMaxRatio));
}

double MotionMinGain(MotionMode mode, double ratio) {
    if (mode == MotionMode::CrtBeam) return 0.3;
    return 1.0 / std::max(1.0, ratio);
}

double MotionDefaultGain(MotionMode mode, double ratio, bool hdr) {
    if (hdr) return 1.0;                         // Headroom above the game's white: as bright as without it, still sharp.
    if (mode == MotionMode::CrtBeam) return ratio < 3.0 ? 0.5 : 0.7;   // Blur Busters: ~0.5 at 120 Hz, ~0.7 at 240 Hz and up.
    return MotionMinGain(mode, ratio);           // Pure black frames.
}

int SubframeSchedule::NextFrame(double& firstWindowStart) {
    const double periodStart = static_cast<double>(frame) * ratio;
    const double periodEnd = periodStart + ratio;
    int count = 0;
    firstWindowStart = static_cast<double>(nextSubframe) - periodStart;
    while (static_cast<double>(nextSubframe + 1) <= periodEnd + 1e-6) { ++nextSubframe; ++count; }
    ++frame;
    // Keep the numbers small: shift both by whole periods once the pair repeats.
    if (frame > 100000 && std::fabs(ratio - std::round(ratio)) < 1e-9) {
        const int64_t whole = static_cast<int64_t>(std::llround(ratio));
        nextSubframe -= frame * whole;
        frame = 0;
    }
    return count;
}

namespace {
double Overlap(double a0, double a1, double b0, double b1) { return std::max(0.0, std::min(a1, b1) - std::max(a0, b0)); }
} // namespace

double BeamLight(double n0, double n1, double n2, double tube, double ratio, double gain, double windowStart) {
    const double k = ratio * gain;
    const double s = tube * ratio;
    const double a = windowStart, b = windowStart + 1.0;
    return Overlap(s, s + n0 * k, a, b) + Overlap(s - ratio, s - ratio + n1 * k, a, b) + Overlap(s - 2 * ratio, s - 2 * ratio + n2 * k, a, b);
}

CrtScan CrtScanFromInt(int value) {
    if (value == static_cast<int>(CrtScan::Global)) return CrtScan::Global;
    if (value == static_cast<int>(CrtScan::Sharp)) return CrtScan::Sharp;
    return CrtScan::Rolling;
}

int MotionShaderScan(MotionMode mode, CrtScan scan) {
    if (mode != MotionMode::CrtBeam) return 0;
    if (scan == CrtScan::Global) return kShaderScanKeepColors;
    return kShaderScanKeepColors + kShaderScanRolling + (scan == CrtScan::Sharp ? kShaderScanSharp : 0);
}

double SharpenStart(double start) {
    const double whole = std::floor(start);
    const double q = start - whole;
    const double q8 = std::pow(q, 8.0), r8 = std::pow(1.0 - q, 8.0);
    return whole + q8 / (q8 + r8);
}

void BeamLightRgb(const double n0[3], const double n1[3], const double n2[3], double tube, double ratio, double gain,
                  double windowStart, int shaderScan, double out[3], double phase) {
    const double k = ratio * gain;
    const double s = (shaderScan & kShaderScanRolling) ? tube * ratio : 0.0;
    const double a = windowStart, b = windowStart + 1.0;
    const double* frames[3]{n0, n1, n2};
    for (int c = 0; c < 3; ++c) out[c] = 0;
    for (int f = 0; f < 3; ++f) {
        // Sharpened on the refresh grid, which is offset from the frame's start at fractional ratios.
        const double grid = a - std::floor(a);
        const double raw = s - f * ratio;
        const double start = ((shaderScan & kShaderScanSharp) ? SharpenStart(raw - grid) + grid : raw) + phase;
        if (shaderScan & kShaderScanKeepColors) {
            // Every channel follows the brightest one's timing, at its own share.
            const double m = std::max({frames[f][0], frames[f][1], frames[f][2]}) * k;
            if (m <= 0) continue;
            const double share = Overlap(start, start + m, a, b) / m;
            for (int c = 0; c < 3; ++c) out[c] += frames[f][c] * k * share;
        } else {
            for (int c = 0; c < 3; ++c) out[c] += Overlap(start, start + frames[f][c] * k, a, b);
        }
    }
}

double MotionDecode(double encoded, double gamma) { return std::pow(std::clamp(encoded, 0.0, 1.0), gamma); }
double MotionEncode(double linear, double gamma) { return std::pow(std::clamp(linear, 0.0, 1.0), 1.0 / gamma); }

size_t DropOverlayPresents(std::vector<FrameRecord>& frames, uint64_t overlayChain) {
    if (!overlayChain) return 0;
    const auto first = std::remove_if(frames.begin(), frames.end(), [&](const FrameRecord& f) { return f.swapChain == overlayChain; });
    const auto removed = static_cast<size_t>(frames.end() - first);
    frames.erase(first, frames.end());
    return removed;
}

// ---------------------------------------------------------------------------
// LCD image-retention guard (1.34)
// ---------------------------------------------------------------------------

LcdSaverStyle LcdSaverFor(double ratio) {
    const double whole = std::round(ratio);
    if (std::fabs(ratio - whole) > 0.03 || whole < 2) return LcdSaverStyle::Off;
    const int n = static_cast<int>(whole);
    if (n % 2) return LcdSaverStyle::Off;
    return n == 2 ? LcdSaverStyle::Sudden : LcdSaverStyle::Gradual;
}

double LcdSaverPhase(LcdSaverStyle style, double now, double second) {
    if (style == LcdSaverStyle::Off || second <= 0) return 0;
    const double t = now / second;
    auto smooth = [](double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); };
    if (style == LcdSaverStyle::Sudden) {
        // 5 s held, then 0.5 s sliding, alternately toward 1 and back to 0.
        constexpr double kHold = 5.0, kSlide = 0.5, kStep = kHold + kSlide;
        const double cycle = std::fmod(t, 2 * kStep);
        if (cycle < kHold) return 0;
        if (cycle < kStep) return smooth((cycle - kHold) / kSlide);
        if (cycle < kStep + kHold) return 1;
        return 1 - smooth((cycle - kStep - kHold) / kSlide);
    }
    // Gradual: 500 s from 0 to 1, 500 s back.
    constexpr double kHalf = 500.0;
    const double cycle = std::fmod(t, 2 * kHalf);
    return cycle < kHalf ? cycle / kHalf : 2 - cycle / kHalf;
}

// ---------------------------------------------------------------------------
// Bright-scene guard (1.33)
// ---------------------------------------------------------------------------

double AblBinUpper(int bin) {
    if (bin >= kAblBins - 1) return 1e30;
    return std::pow(2.0, (bin - (kAblBins - 2)) / 2.0);   // Half-stop bins up to the peak (bin 14 ends at 1).
}

double AblBudgetNits(double maxFullFrameNits, double peakNits) {
    double budget = maxFullFrameNits >= 80.0 ? maxFullFrameNits : kAblDefaultBudgetNits;
    if (peakNits > 0) budget = std::min(budget, peakNits);
    return budget;
}

namespace {
double AblSamples(const float* bins) {
    double n = 0;
    for (int b = 0; b < kAblBins; ++b) n += std::max(0.0f, bins[2 * b]);
    return n;
}
} // namespace

double AblDemand(const float* bins, double ceiling) {
    const double n = AblSamples(bins);
    if (n <= 0) return 0;
    double light = 0;
    for (int b = 0; b < kAblBins; ++b) {
        const double count = std::max(0.0f, bins[2 * b]);
        const double sum = std::max(0.0f, bins[2 * b + 1]);
        const double lower = b == 0 ? 0.0 : AblBinUpper(b - 1);
        const double upper = AblBinUpper(b);
        if (upper <= ceiling) light += sum;
        else if (lower >= ceiling) light += count * ceiling;
        else light += std::min(sum, count * ceiling);
    }
    return light / n;
}

double AblGameAverage(const float* bins, double lightPerFrame) {
    const double n = AblSamples(bins);
    if (n <= 0 || lightPerFrame <= 0) return 0;
    double sum = 0;
    for (int b = 0; b < kAblBins; ++b) sum += std::max(0.0f, bins[2 * b + 1]);
    return sum / n / lightPerFrame;
}

namespace {
// The lit refresh may average this much (fraction of peak).
double AblAllowed(const float* bins, double peakNits, double budgetNits, double lightPerFrame) {
    if (peakNits <= 0) return 1.0;
    return std::max(budgetNits / peakNits, AblGameAverage(bins, lightPerFrame));
}
} // namespace

double AblTargetCeiling(const float* bins, double peakNits, double budgetNits, double lightPerFrame) {
    const double allowed = AblAllowed(bins, peakNits, budgetNits, lightPerFrame);
    if (AblDemand(bins, 1.0) <= allowed) return 1.0;
    // Demand rises with the ceiling; at ceiling = allowed it can't exceed allowed.
    double lo = std::clamp(allowed, 0.01, 1.0), hi = 1.0;
    for (int i = 0; i < 30; ++i) {
        const double mid = (lo + hi) / 2;
        if (AblDemand(bins, mid) <= allowed) lo = mid; else hi = mid;
    }
    return lo;
}

double AblSmoother::Update(double target) {
    target = std::clamp(target, 0.01, 1.0);
    value += (target - value) * (target < value ? 0.5 : 0.03);
    if (std::fabs(target - value) < 1e-4) value = target;
    return value;
}

} // namespace spikebuster::core
