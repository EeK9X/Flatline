#include "frame_analysis.h"
#include "gsync.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <istream>
#include <ostream>
#include <sstream>

namespace spikebuster::core {
namespace {

std::wstring Fixed(double value, int decimals) {
    wchar_t buffer[64]{};
    std::swprintf(buffer, 64, L"%.*f", decimals, value);
    return buffer;
}

std::string FixedA(double value, int decimals) {
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}

std::wstring Grouped(size_t value) {
    std::wstring digits = std::to_wstring(value);
    std::wstring out;
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        out += digits[i];
        const size_t remaining = n - i - 1;
        if (remaining > 0 && remaining % 3 == 0) out += L',';
    }
    return out;
}

std::wstring Hex(uint64_t value) {
    wchar_t buffer[32]{};
    std::swprintf(buffer, 32, L"0x%llX", static_cast<unsigned long long>(value));
    return buffer;
}

std::string CsvField(const std::string& value) {
    if (value.find_first_of(",\"\r\n") == std::string::npos) return value;
    std::string out = "\"";
    for (char c : value) { if (c == '"') out += '"'; out += c; }
    return out + "\"";
}

double PercentDiff(double ours, double reference) {
    if (reference == 0) return ours == 0 ? 0 : 100.0;
    return (ours - reference) / reference * 100.0;
}

std::string LowerAscii(std::string value) {
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return value;
}

std::vector<std::string> SplitCsvLine(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') { field += '"'; ++i; }
            else if (c == '"') quoted = false;
            else field += c;
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            fields.push_back(field); field.clear();
        } else if (c != '\r' && c != '\n') {
            field += c;
        }
    }
    fields.push_back(field);
    return fields;
}

// "NA", empty or unparsable -> 0.
float ParseMs(const std::string& text) {
    if (text.empty() || text == "NA") return 0;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(value) || value < 0) return 0;
    return static_cast<float>(value);
}

// "2 (9.4 s)", or "0".
std::wstring PauseCount(const FrameStats& s) {
    std::wstring text = std::to_wstring(s.pauses);
    if (s.pauses) text += L" (" + Fixed(s.pauseSeconds, 1) + L" s)";
    return text;
}

// Percentile() of `total` values given as how often each occurs.
double CountedPercentile(const std::map<float, size_t>& counts, size_t total, double p) {
    if (total == 0) return 0;
    const double position = p * static_cast<double>(total - 1);
    const size_t lowIndex = static_cast<size_t>(std::floor(position));
    const double fraction = position - static_cast<double>(lowIndex);
    // The low percentiles from the front, the high ones (few frames above them) from the back.
    auto at = p < 0.9 ? counts.begin() : std::prev(counts.end());
    size_t end = p < 0.9 ? at->second : total;   // Frames up to and including this value.
    if (p < 0.9) while (end <= lowIndex) end += (++at)->second;
    else while (end - at->second > lowIndex) { end -= at->second; --at; }
    const double low = at->first;
    if (fraction == 0 || lowIndex + 1 >= total) return low;
    const double high = lowIndex + 1 < end ? low : std::next(at)->first;
    return low + (high - low) * fraction;
}

} // namespace

const wchar_t* FlickerRiskName(FlickerRisk risk) {
    switch (risk) {
    case FlickerRisk::Low: return L"LOW";
    case FlickerRisk::Moderate: return L"MODERATE";
    case FlickerRisk::High: return L"HIGH";
    default: return L"UNKNOWN";
    }
}

double Percentile(std::vector<float> values, double p) {
    if (values.empty()) return 0;
    p = std::clamp(p, 0.0, 1.0);
    const double position = p * static_cast<double>(values.size() - 1);
    const size_t lowIndex = static_cast<size_t>(std::floor(position));
    const double fraction = position - static_cast<double>(lowIndex);
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lowIndex), values.end());
    const double low = values[lowIndex];
    if (fraction == 0 || lowIndex + 1 >= values.size()) return low;
    const double high = *std::min_element(values.begin() + static_cast<std::ptrdiff_t>(lowIndex) + 1, values.end());
    return low + (high - low) * fraction;
}

void MarkCoveredFrames(std::vector<FrameRecord>& frames) {
    for (auto& f : frames) {
        f.flags |= kFrameCovered;
        f.msUntilDisplayed = 0;
        f.msBetweenDisplayChange = 0;
    }
}

FrameAnalyzer::FrameAnalyzer(AnalyzerConfig config) : m_config(config) {}

void FrameAnalyzer::Reset() {
    m_frames.clear();
    m_chains.clear();
    m_session.clear();
    m_truncated = false;
}

void FrameAnalyzer::Add(FrameRecord frame) {
    frame.flags &= kFrameCovered;
    const float interval = frame.msBetweenDisplayChange;
    if (m_config.pauseMs > 0 && (frame.msBetweenPresents >= m_config.pauseMs || interval >= m_config.pauseMs)) {
        // A pause, not a stutter: count it, and start the swap chain's history over.
        frame.flags = static_cast<uint16_t>(kFramePause | (frame.flags & kFrameCovered));
        m_chains.erase(frame.swapChain);
    } else if (interval > 0) {
        auto& chain = m_chains[frame.swapChain];
        if (chain.sorted.size() >= std::max<size_t>(1, m_config.minReferenceFrames)) {
            const size_t n = chain.sorted.size();
            const double median = n % 2 ? chain.sorted[n / 2] : 0.5 * (static_cast<double>(chain.sorted[n / 2 - 1]) + chain.sorted[n / 2]);
            frame.flags |= kFrameRated;
            if (std::fabs(interval - median) <= m_config.flatToleranceMs) frame.flags |= kFrameFlat;
            if (IsSpike(interval, median, m_config)) frame.flags |= kFrameSpike;
        }
        // Short average for swing detection, kept for every displayed frame.
        const size_t swingFrames = std::max<size_t>(1, m_config.swingFrames);
        if (chain.recent.size() < swingFrames) chain.recent.push_back(interval);
        else { chain.recent[chain.recentNext] = interval; chain.recentNext = (chain.recentNext + 1) % swingFrames; }
        if ((frame.flags & kFrameRated) && chain.recent.size() >= swingFrames) {
            // Reference: the rolling mean, which (unlike the median) stays put when
            // intervals alternate between two values.
            const double reference = chain.historySum / static_cast<double>(chain.history.size());
            double sum = 0;
            for (float v : chain.recent) sum += v;
            const double shortAverage = sum / static_cast<double>(chain.recent.size());
            const double change = reference > 0 ? std::fabs(shortAverage - reference) / reference : 0;
            // Hysteresis: a swing ends once the short average is back within half the threshold.
            if (!chain.inSwing && change > m_config.swingRatio) { frame.flags |= kFrameSwing; chain.inSwing = true; }
            else if (chain.inSwing && change < m_config.swingRatio * 0.5) chain.inSwing = false;
        }
        if (m_config.vrrMinHz > 0 && m_config.lfcMaxHz > m_config.vrrMinHz) {
            // The driver picks the multiplier from a running estimate: 30% weight on the
            // newest frame, and a frame over 5x the estimate is skipped once as a hitch,
            // then the filter rests for 10 frames (driver defaults).
            if (chain.lfcEstimate <= 0) chain.lfcEstimate = interval;
            else if (interval > 5.0 * chain.lfcEstimate && chain.lfcHitchCooldown == 0) chain.lfcHitchCooldown = 10;
            else chain.lfcEstimate += 0.30 * (interval - chain.lfcEstimate);
            if (chain.lfcHitchCooldown > 0) --chain.lfcHitchCooldown;
            const int multiplier = LfcChoose(chain.lfcEstimate, chain.lfcMultiplier, 1000.0 / m_config.lfcMaxHz, 1000.0 / m_config.vrrMinHz, m_config.lfcFrameSplit);
            if (multiplier > 1) {
                frame.flags |= kFrameLfc;
                if (chain.lfcMultiplier == 1) frame.flags |= kFrameLfcEntry;
            }
            chain.lfcMultiplier = multiplier;
            chain.inLfc = multiplier > 1;
        } else if (m_config.vrrMinHz > 0 && interval > 1000.0 / m_config.vrrMinHz) {
            frame.flags |= kFrameLfc;
            if (!chain.inLfc) frame.flags |= kFrameLfcEntry;
            chain.inLfc = true;
        } else {
            chain.inLfc = false;
        }
        if (m_config.lowRateHz > 0 && interval > 1000.0 / m_config.lowRateHz) frame.flags |= kFrameLowRate;

        // Uneven pacing: large changes that keep reversing direction.
        if (!chain.history.empty() && m_config.unevenSwingRatio > 0) {
            const double mean = chain.historySum / static_cast<double>(chain.history.size());
            const float delta = interval - chain.previous;
            if (chain.inUneven) chain.sinceFlipMs += interval;
            if (std::fabs(delta) >= mean * m_config.unevenSwingRatio) {
                const bool flip = chain.lastDelta != 0 && (delta > 0) != (chain.lastDelta > 0);
                chain.flips = flip ? chain.flips + 1 : 0;
                chain.lastDelta = delta;
                if (flip && chain.flips >= std::max(1, m_config.unevenMinFlips)) {
                    if (!chain.inUneven) frame.flags |= kFrameUnevenEntry;
                    chain.inUneven = true;
                    chain.sinceFlipMs = 0;
                }
            } else {
                chain.flips = 0;
                chain.lastDelta = 0;
            }
            if (chain.inUneven && chain.sinceFlipMs >= m_config.unevenGapMs) chain.inUneven = false;
        }

        // Rolling median window.
        const size_t capacity = std::max<size_t>(1, m_config.referenceFrames);
        chain.historySum += interval;
        if (chain.history.size() < capacity) {
            chain.history.push_back(interval);
        } else {
            const float evicted = chain.history[chain.next];
            chain.historySum -= evicted;
            chain.sorted.erase(std::lower_bound(chain.sorted.begin(), chain.sorted.end(), evicted));
            chain.history[chain.next] = interval;
            chain.next = (chain.next + 1) % capacity;
        }
        chain.sorted.insert(std::upper_bound(chain.sorted.begin(), chain.sorted.end(), interval), interval);
        chain.previous = interval;
    }
    if (m_maxFrames > 0 && m_frames.size() >= m_maxFrames) {
        DropOldest(std::min(std::max<size_t>(1, m_maxFrames / 10), m_frames.size()));
        m_truncated = true;
    }
    m_frames.push_back(frame);
    if (m_config.keepSessionStats) m_session[frame.swapChain].Add(frame);
}

void FrameAnalyzer::DropOldest(size_t count) {
    const auto end = m_frames.begin() + static_cast<std::ptrdiff_t>(count);
    if (m_config.keepSessionStats) {
        // Only the dropped frames are looked up in the counted times, the slow part; the sums are added up again,
        // which is quick and leaves no rounding behind.
        for (auto dropped = m_frames.begin(); dropped != end; ++dropped) m_session[dropped->swapChain].ForgetTimes(*dropped);
        for (auto& [chain, session] : m_session) static_cast<Totals&>(session) = {};
        for (auto kept = end; kept != m_frames.end(); ++kept) m_session[kept->swapChain].Totals::Add(*kept);
        std::erase_if(m_session, [](const auto& session) { return session.second.counts.frames == 0; });
    }
    m_frames.erase(m_frames.begin(), end);
}

double FrameAnalyzer::SessionSeconds() const {
    if (m_frames.size() < 2 || m_qpcFrequency == 0) return 0;
    uint64_t lo = UINT64_MAX, hi = 0;
    for (const auto& f : m_frames) { lo = std::min(lo, f.presentQpc); hi = std::max(hi, f.presentQpc); }
    return static_cast<double>(hi - lo) / static_cast<double>(m_qpcFrequency);
}

size_t FrameAnalyzer::RecentBegin(double seconds, uint64_t& cutoffQpc) const {
    uint64_t newest = 0;
    for (size_t i = m_frames.size(); i > 0 && i + 512 > m_frames.size(); --i) newest = std::max(newest, m_frames[i - 1].presentQpc);
    const uint64_t span = static_cast<uint64_t>(std::max(0.0, seconds) * static_cast<double>(m_qpcFrequency));
    cutoffQpc = newest > span ? newest - span : 0;
    // Frames arrive almost in present order; V2 metrics hold a displayed frame back
    // until the next one is displayed, and swap chains interleave. Walk back past the
    // cutoff by a full second of slack so no in-range frame is missed.
    const uint64_t stop = cutoffQpc > m_qpcFrequency ? cutoffQpc - m_qpcFrequency : 0;
    size_t index = m_frames.size();
    while (index > 0 && m_frames[index - 1].presentQpc >= stop) --index;
    return index;
}

uint64_t FrameAnalyzer::BusiestChain(size_t begin, uint64_t beginQpc, uint64_t endQpc) const {
    std::unordered_map<uint64_t, size_t> counts;
    for (size_t i = begin; i < m_frames.size(); ++i)
        if (const auto& f = m_frames[i]; f.presentQpc >= beginQpc && f.presentQpc <= endQpc) ++counts[f.swapChain];
    uint64_t busiest = 0;
    size_t best = 0;
    for (const auto& [chain, count] : counts)
        if (count > best || (count == best && chain < busiest)) { best = count; busiest = chain; }
    return busiest;
}

FrameStats FrameAnalyzer::Stats() const {
    if (!m_config.keepSessionStats) return StatsBetween(0, UINT64_MAX);
    const SessionTotals* busiest = nullptr;
    for (const auto& [chain, totals] : m_session)
        if (!busiest || totals.counts.frames > busiest->counts.frames ||
            (totals.counts.frames == busiest->counts.frames && chain < busiest->counts.swapChain)) busiest = &totals;
    if (!busiest) return {};
    return Finish(*busiest, [&](bool display, double p) { return CountedPercentile(display ? busiest->displayIntervals : busiest->frameTimes, display ? busiest->counts.displayIntervals : busiest->counts.presentIntervals, p); });
}

FrameStats FrameAnalyzer::RecentStats(double seconds) const {
    uint64_t cutoff = 0;
    const size_t begin = RecentBegin(seconds, cutoff);
    return Summarize(begin, cutoff, UINT64_MAX, 0);
}

FrameStats FrameAnalyzer::StatsBetween(uint64_t beginQpc, uint64_t endQpc, uint64_t swapChain) const {
    return Summarize(0, beginQpc, endQpc, swapChain);
}

std::vector<FrameRecord> FrameAnalyzer::RecentFrames(double seconds) const {
    uint64_t cutoff = 0;
    const size_t begin = RecentBegin(seconds, cutoff);
    const uint64_t chain = BusiestChain(begin, cutoff, UINT64_MAX);
    std::vector<FrameRecord> out;
    out.reserve(m_frames.size() - begin);
    for (size_t i = begin; i < m_frames.size(); ++i)
        if (const auto& f = m_frames[i]; f.swapChain == chain && f.presentQpc >= cutoff) out.push_back(f);
    return out;
}

void FrameAnalyzer::Totals::Add(const FrameRecord& f) {
    auto& s = counts;
    s.swapChain = f.swapChain;
    ++s.frames;
    firstQpc = std::min(firstQpc, f.presentQpc);
    lastQpc = std::max(lastQpc, f.presentQpc);
    if (f.flags & kFrameCovered) ++s.covered;
    else if (f.Displayed()) ++s.displayed;
    else ++s.dropped;
    if (f.flags & kFramePause) {
        ++s.pauses;
        s.pauseSeconds += std::max(f.msBetweenPresents, f.msBetweenDisplayChange) / 1000.0;
        return;
    }
    if (f.flags & kFrameUnevenEntry) ++s.unevenEpisodes;
    if (f.msBetweenPresents > 0) {
        ++s.presentIntervals;
        frameTimeSum += f.msBetweenPresents;
        s.maxFrameTimeMs = std::max(s.maxFrameTimeMs, static_cast<double>(f.msBetweenPresents));
    }
    const double d = f.msBetweenDisplayChange;
    if (d > 0) {
        ++s.displayIntervals;
        displaySum += d;
        displaySquares += d * d;
        if (f.flags & kFrameLfc) lfcTime += d;
        if (f.flags & kFrameLowRate) lowRateTime += d;
    }
    if (f.flags & kFrameRated) {
        ++s.rated;
        if (f.flags & kFrameFlat) ++s.flat;
        if (f.flags & kFrameSpike) ++s.spikes;
        if (f.flags & kFrameSwing) ++s.swings;
    }
    if (f.flags & kFrameLfcEntry) ++s.lfcCrossings;
}

void FrameAnalyzer::SessionTotals::Add(const FrameRecord& f) {
    Totals::Add(f);
    if (f.flags & kFramePause) return;
    if (f.msBetweenPresents > 0) ++frameTimes[f.msBetweenPresents];
    if (f.msBetweenDisplayChange > 0) ++displayIntervals[f.msBetweenDisplayChange];
}

void FrameAnalyzer::SessionTotals::ForgetTimes(const FrameRecord& f) {
    if (f.flags & kFramePause) return;
    const auto forget = [](std::map<float, size_t>& times, float ms) {
        if (const auto time = times.find(ms); time != times.end() && --time->second == 0) times.erase(time);
    };
    forget(frameTimes, f.msBetweenPresents);
    forget(displayIntervals, f.msBetweenDisplayChange);
}

FrameStats FrameAnalyzer::Summarize(size_t begin, uint64_t beginQpc, uint64_t endQpc, uint64_t swapChain) const {
    if (swapChain == 0) swapChain = BusiestChain(begin, beginQpc, endQpc);
    Totals totals;
    totals.counts.swapChain = swapChain;
    std::vector<float> frameTimes, displayIntervals;
    for (size_t i = begin; i < m_frames.size(); ++i) {
        const auto& f = m_frames[i];
        if (f.swapChain != swapChain || f.presentQpc < beginQpc || f.presentQpc > endQpc) continue;
        totals.Add(f);
        if (f.flags & kFramePause) continue;
        if (f.msBetweenPresents > 0) frameTimes.push_back(f.msBetweenPresents);
        if (f.msBetweenDisplayChange > 0) displayIntervals.push_back(f.msBetweenDisplayChange);
    }
    return Finish(totals, [&](bool display, double p) { return Percentile(display ? displayIntervals : frameTimes, p); });
}

// percentile(display, p): of the display intervals, or of the frame times.
template <typename PercentileOf> FrameStats FrameAnalyzer::Finish(const Totals& t, PercentileOf percentile) const {
    FrameStats s = t.counts;
    if (s.frames == 0) return s;
    // 2.16: when Flatline's motion clarity window covered most frames, the few shown around it don't speak for the rest
    // (a 14-minute session read "171.2 Hz, flicker risk moderate"), so the display isn't rated.
    if (s.covered > s.displayed) s.displayIntervals = s.rated = s.flat = s.spikes = s.swings = s.lfcCrossings = s.unevenEpisodes = 0;
    if (m_qpcFrequency > 0 && t.lastQpc > t.firstQpc) s.seconds = static_cast<double>(t.lastQpc - t.firstQpc) / static_cast<double>(m_qpcFrequency);
    if (s.presentIntervals > 0) {
        s.avgFrameTimeMs = t.frameTimeSum / static_cast<double>(s.presentIntervals);
        s.avgFps = s.avgFrameTimeMs > 0 ? 1000.0 / s.avgFrameTimeMs : 0;
        s.p50FrameTimeMs = percentile(false, 0.50);
        s.p99FrameTimeMs = percentile(false, 0.99);
        s.p999FrameTimeMs = percentile(false, 0.999);
        s.low1Fps = s.p99FrameTimeMs > 0 ? 1000.0 / s.p99FrameTimeMs : 0;
        s.low01Fps = s.p999FrameTimeMs > 0 ? 1000.0 / s.p999FrameTimeMs : 0;
    }
    if (s.displayIntervals > 0) {
        const double n = static_cast<double>(s.displayIntervals);
        s.avgDisplayIntervalMs = t.displaySum / n;
        s.avgDisplayFps = s.avgDisplayIntervalMs > 0 ? 1000.0 / s.avgDisplayIntervalMs : 0;
        s.stdDevDisplayMs = std::sqrt(std::max(0.0, t.displaySquares / n - s.avgDisplayIntervalMs * s.avgDisplayIntervalMs));
        s.medianDisplayIntervalMs = percentile(true, 0.50);
        s.p99DisplayIntervalMs = percentile(true, 0.99);
        s.displayLow1Fps = s.p99DisplayIntervalMs > 0 ? 1000.0 / s.p99DisplayIntervalMs : 0;
        s.lfcTimePct = t.displaySum > 0 ? t.lfcTime / t.displaySum * 100.0 : 0;
        s.lowRateTimePct = t.displaySum > 0 ? t.lowRateTime / t.displaySum * 100.0 : 0;
    }
    if (s.rated > 0) s.flatnessPct = static_cast<double>(s.flat) / static_cast<double>(s.rated) * 100.0;

    // Flicker risk heuristic (to be calibrated on the S90F in Phase 3):
    //  - sustained refresh-rate swings (45%), saturating at 30 per minute;
    //  - time spent below the low-rate threshold (25%), saturating at half the time;
    //  - LFC crossings (30%), saturating at 3 per minute.
    // Until 1.1 every frame that differed 10% from the previous one counted, so
    // ordinary ±1 ms jitter at 120 fps read as constant swinging (user report, 2026-11-05).
    if (s.displayIntervals > 0) {
        const double minutes = t.displaySum / 60000.0;
        s.swingsPerMinute = minutes > 0 ? static_cast<double>(s.swings) / minutes : 0;
        s.unevenPerMinute = minutes > 0 ? static_cast<double>(s.unevenEpisodes) / minutes : 0;
        const double swing = std::min(1.0, s.swingsPerMinute / 30.0);
        const double lowRate = std::min(1.0, s.lowRateTimePct / 100.0 / 0.5);
        const double lfc = minutes > 0 ? std::min(1.0, static_cast<double>(s.lfcCrossings) / minutes / 3.0) : 0;
        s.flickerScore = static_cast<int>(std::lround(100.0 * (0.45 * swing + 0.25 * lowRate + 0.30 * lfc)));
        s.flickerRisk = s.flickerScore < 25 ? FlickerRisk::Low : s.flickerScore < 60 ? FlickerRisk::Moderate : FlickerRisk::High;
    }
    return s;
}

std::wstring FrameSummaryLine(const FrameStats& s) {
    if (s.frames == 0) return L"FRAMES   waiting for frame data";
    std::wstring line = L"FRAMES   " + Fixed(s.avgFps, 1) + L" fps · 1% low " + Fixed(s.low1Fps, 1);
    if (s.rated > 0) line += L" · flat " + Fixed(s.flatnessPct, 1) + L"%";
    line += L" · spikes " + std::to_wstring(s.spikes) + L" · LFC " + std::to_wstring(s.lfcCrossings);
    line += L" · flicker ";
    line += FlickerRiskName(s.flickerRisk);
    return line;
}

std::wstring FrameStatsReport(const FrameStats& s, const wchar_t* title, const FrameGenSummary& gen) {
    // Short lines (about 36 characters) so two columns fit side by side in a compact window.
    std::wstring out = title ? title : L"";
    if (s.frames == 0) return out + L"\nNo frames yet.";
    out += L"\nFrames: " + Grouped(s.frames) + L" in " + Fixed(s.seconds, 1) + L" s";
    if (s.dropped) out += L" (" + Grouped(s.dropped) + L" dropped)";
    out += L"\nAverage: " + Fixed(s.avgFps, 1) + L" fps (" + Fixed(s.avgFrameTimeMs, 2) + L" ms)";
    if (gen.samples) {
        out += L"\nReal / generated FPS: ";
        if (!gen.found) out += L"nothing that generates frames was found";
        else if (!gen.known) out += L"can't be told apart in this game";
        else out += FrameGenSummaryText(gen) + (gen.generatingPct > 0 ? L" (" + Fixed(gen.generatingPct, 0) + L"% of the time)" : std::wstring());
    }
    out += L"\n1% / 0.1% low: " + Fixed(s.low1Fps, 1) + L" / " + Fixed(s.low01Fps, 1) + L" fps";
    out += L"\nFrame time p99: " + Fixed(s.p99FrameTimeMs, 2) + L" ms (max " + Fixed(s.maxFrameTimeMs, 1) + L")";
    if (s.displayIntervals > 0) {
        out += L"\nDisplay: " + Fixed(s.avgDisplayFps, 1) + L" Hz, jitter ±" + Fixed(s.stdDevDisplayMs, 2) + L" ms";
        out += L"\nFlatness: " + (s.rated > 0 ? Fixed(s.flatnessPct, 1) + L"% within ±0.5 ms" : std::wstring(L"not rated yet"));
        out += L"\nSpikes " + std::to_wstring(s.spikes) + L" · Swings " + std::to_wstring(s.swings) + L" · LFC " + std::to_wstring(s.lfcCrossings);
        out += L"\nUneven pacing " + std::to_wstring(s.unevenEpisodes) + L" · Pauses " + PauseCount(s);
        out += L"\nIn LFC " + Fixed(s.lfcTimePct, 1) + L"% · Below 80 Hz " + Fixed(s.lowRateTimePct, 1) + L"%";
        out += L"\nFlicker risk: ";
        out += FlickerRiskName(s.flickerRisk);
        out += L" (" + std::to_wstring(s.flickerScore) + L"/100)";
    } else if (s.covered) {
        // 1.72: the game's frames went under Flatline's motion clarity window; the display showed Flatline's pictures.
        out += L"\nDisplay timing: not rated while Flatline's motion clarity window covers the game (see the Motion clarity lines)";
    } else {
        out += L"\nDisplay timing: not reported yet";
    }
    return out;
}

std::vector<FrameStatsRow> FrameStatsRows(const FrameStats& s, const FrameGenSummary& gen) {
    const bool any = s.frames > 0, display = any && s.displayIntervals > 0;
    const std::wstring none = L"\u2014";
    std::vector<FrameStatsRow> rows;
    rows.reserve(kFrameStatsRowCount);
    rows.push_back({L"Frames", any ? Grouped(s.frames) + L" in " + Fixed(s.seconds, 1) + L" s" : none});
    rows.push_back({L"Dropped", any ? Grouped(s.dropped) : none});
    rows.push_back({L"Average", any ? Fixed(s.avgFps, 1) + L" fps" : none});
    rows.push_back({L"Real / generated FPS", any ? FrameGenSummaryText(gen) : none});
    rows.push_back({L"1% / 0.1% low", any ? Fixed(s.low1Fps, 1) + L" / " + Fixed(s.low01Fps, 1) : none});
    rows.push_back({L"Frame time p99 / max", any ? Fixed(s.p99FrameTimeMs, 2) + L" / " + Fixed(s.maxFrameTimeMs, 1) + L" ms" : none});
    rows.push_back({L"Display rate", display ? Fixed(s.avgDisplayFps, 1) + L" Hz" : none});
    rows.push_back({L"Display jitter", display ? L"\u00B1" + Fixed(s.stdDevDisplayMs, 2) + L" ms" : none});
    rows.push_back({L"Flatness (\u00B10.5 ms)", display && s.rated > 0 ? Fixed(s.flatnessPct, 1) + L"%" : none});
    rows.push_back({L"Spikes / swings / LFC", display ? std::to_wstring(s.spikes) + L" / " + std::to_wstring(s.swings) + L" / " + std::to_wstring(s.lfcCrossings) : none});
    rows.push_back({L"Uneven pacing / pauses", display ? std::to_wstring(s.unevenEpisodes) + L" / " + PauseCount(s) : none});
    rows.push_back({L"In LFC / below 80 Hz", display ? Fixed(s.lfcTimePct, 1) + L"% / " + Fixed(s.lowRateTimePct, 1) + L"%" : none});
    rows.push_back({L"Flicker risk", display ? std::wstring(FlickerRiskName(s.flickerRisk)) + L" (" + std::to_wstring(s.flickerScore) + L"/100)" : none});
    return rows;
}

void WriteFramesCsv(std::ostream& out, const std::vector<FrameRecord>& frames, uint64_t qpcFrequency,
    const std::string& application, uint32_t processId, const std::vector<FrameGenSample>& gen) {
    out << "Application,ProcessID,SwapChainAddress,TimeInQPC,TimeInSeconds,MsBetweenPresents,MsBetweenDisplayChange,"
           "MsUntilDisplayed,Dropped,Rated,Flat,Spike,RateSwing,LFC,LFCCrossing,BelowLowRate,Pause,UnevenStart,RealFps,GeneratedFps\n";
    uint64_t first = UINT64_MAX;
    for (const auto& f : frames) first = std::min(first, f.presentQpc);
    const std::string app = CsvField(application);
    char hex[32]{};
    for (const auto& f : frames) {
        std::snprintf(hex, sizeof(hex), "0x%llX", static_cast<unsigned long long>(f.swapChain));
        const double seconds = qpcFrequency ? static_cast<double>(f.presentQpc - first) / static_cast<double>(qpcFrequency) : 0;
        out << app << ',' << processId << ',' << hex << ',' << f.presentQpc << ',' << FixedA(seconds, 6) << ','
            << FixedA(f.msBetweenPresents, 4) << ','
            << (f.msBetweenDisplayChange > 0 ? FixedA(f.msBetweenDisplayChange, 4) : std::string("NA")) << ','
            << (f.msUntilDisplayed > 0 ? FixedA(f.msUntilDisplayed, 4) : std::string("NA")) << ','
            << (f.Displayed() ? 0 : 1) << ','
            << ((f.flags & kFrameRated) ? 1 : 0) << ',' << ((f.flags & kFrameFlat) ? 1 : 0) << ','
            << ((f.flags & kFrameSpike) ? 1 : 0) << ',' << ((f.flags & kFrameSwing) ? 1 : 0) << ','
            << ((f.flags & kFrameLfc) ? 1 : 0) << ',' << ((f.flags & kFrameLfcEntry) ? 1 : 0) << ','
            << ((f.flags & kFrameLowRate) ? 1 : 0) << ',' << ((f.flags & kFramePause) ? 1 : 0) << ','
            << ((f.flags & kFrameUnevenEntry) ? 1 : 0) << ',';
        const auto* reading = FrameGenSampleAt(gen, f.presentQpc, qpcFrequency);
        if (reading && reading->rates.known) out << FixedA(reading->rates.realFps, 1) << ',' << FixedA(reading->rates.GeneratedFps(), 1) << '\n';
        else out << "NA,NA\n";
    }
}

std::string SessionLogHeader() {
    return "Started,Application,ProcessID,Seconds,Frames,NotDisplayed,AvgFps,Low1PctFps,Low01PctFps,P99FrameTimeMs,"
           "MaxFrameTimeMs,AvgDisplayHz,DisplayJitterMs,FlatnessPct,Spikes,RateSwings,LfcCrossings,LfcTimePct,"
           "Below80HzTimePct,FlickerScore,FlickerRisk,Truncated,UnevenPacing,Pauses,PauseSeconds,RealFps,GeneratedFps,FrameGenTimePct\n";
}

std::string SessionLogRow(const SessionInfo& session, const FrameStats& s, const FrameGenSummary& gen) {
    std::string risk;
    for (const wchar_t* p = FlickerRiskName(s.flickerRisk); *p; ++p) risk += static_cast<char>(*p);
    std::ostringstream out;
    out << CsvField(session.startedLocal) << ',' << CsvField(session.application) << ',' << session.processId << ','
        << FixedA(s.seconds, 1) << ',' << s.frames << ',' << s.dropped << ','
        << FixedA(s.avgFps, 2) << ',' << FixedA(s.low1Fps, 2) << ',' << FixedA(s.low01Fps, 2) << ','
        << FixedA(s.p99FrameTimeMs, 3) << ',' << FixedA(s.maxFrameTimeMs, 3) << ','
        << FixedA(s.avgDisplayFps, 2) << ',' << FixedA(s.stdDevDisplayMs, 3) << ','
        << FixedA(s.flatnessPct, 2) << ',' << s.spikes << ',' << s.swings << ',' << s.lfcCrossings << ','
        << FixedA(s.lfcTimePct, 2) << ',' << FixedA(s.lowRateTimePct, 2) << ','
        << s.flickerScore << ',' << risk << ',' << (session.truncated ? 1 : 0) << ','
        << s.unevenEpisodes << ',' << s.pauses << ',' << FixedA(s.pauseSeconds, 1) << ',';
    if (gen.known) out << FixedA(gen.realFps, 1) << ',' << FixedA(gen.Rates().GeneratedFps(), 1) << ',' << FixedA(gen.generatingPct, 1) << '\n';
    else out << "NA,NA,NA\n";
    return out.str();
}

bool ParsePresentMonCsv(std::istream& in, std::vector<FrameRecord>& frames, std::string& error) {
    frames.clear();
    std::string line;
    if (!std::getline(in, line)) { error = "The PresentMon file is empty."; return false; }
    if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) line.erase(0, 3);
    const auto header = SplitCsvLine(line);
    auto column = [&](std::initializer_list<const char*> names) -> int {
        for (const char* name : names) {
            for (size_t i = 0; i < header.size(); ++i) if (LowerAscii(header[i]) == LowerAscii(name)) return static_cast<int>(i);
        }
        return -1;
    };
    const int qpcColumn = column({"TimeInQPC", "CPUStartQPC"});
    const int chainColumn = column({"SwapChainAddress"});
    const int presentsColumn = column({"MsBetweenPresents"});
    const int displayColumn = column({"MsBetweenDisplayChange"});
    const int untilColumn = column({"MsUntilDisplayed"});
    if (qpcColumn < 0) { error = "The PresentMon file has no QPC time column. Record it with --qpc_time."; return false; }
    if (chainColumn < 0 || presentsColumn < 0 || displayColumn < 0 || untilColumn < 0) {
        error = "The PresentMon file is missing SwapChainAddress, MsBetweenPresents, MsBetweenDisplayChange or MsUntilDisplayed. "
                "Record it with PresentMon 2.x default metrics (no --v1_metrics or --v2_metrics).";
        return false;
    }
    const size_t needed = static_cast<size_t>(std::max({qpcColumn, chainColumn, presentsColumn, displayColumn, untilColumn})) + 1;
    while (std::getline(in, line)) {
        if (line.empty() || line == "\r") continue;
        const auto fields = SplitCsvLine(line);
        if (fields.size() < needed) continue;
        FrameRecord f;
        f.presentQpc = std::strtoull(fields[static_cast<size_t>(qpcColumn)].c_str(), nullptr, 10);
        f.swapChain = std::strtoull(fields[static_cast<size_t>(chainColumn)].c_str(), nullptr, 0);
        f.msBetweenPresents = ParseMs(fields[static_cast<size_t>(presentsColumn)]);
        f.msBetweenDisplayChange = ParseMs(fields[static_cast<size_t>(displayColumn)]);
        f.msUntilDisplayed = ParseMs(fields[static_cast<size_t>(untilColumn)]);
        if (f.presentQpc == 0) continue;
        frames.push_back(f);
    }
    if (frames.empty()) { error = "The PresentMon file has no frames. Was the game running and in front during the capture?"; return false; }
    return true;
}

PresentMonComparison CompareWithPresentMon(const FrameAnalyzer& ours, const std::vector<FrameRecord>& presentMon) {
    PresentMonComparison c;
    FrameAnalyzer reference(ours.Config());
    reference.SetQpcFrequency(ours.QpcFrequency());
    reference.SetMaxFrames(0);
    for (const auto& f : presentMon) reference.Add(f);
    c.presentMon = reference.Stats();
    if (c.presentMon.frames == 0) return c;
    uint64_t first = UINT64_MAX, last = 0;
    for (const auto& f : reference.Frames()) {
        if (f.swapChain != c.presentMon.swapChain) continue;
        first = std::min(first, f.presentQpc);
        last = std::max(last, f.presentQpc);
    }
    c.ours = ours.StatsBetween(first, last, c.presentMon.swapChain);
    c.usable = c.ours.frames > 0;
    if (!c.usable) return c;
    c.frameCountDiffPct = PercentDiff(static_cast<double>(c.ours.frames), static_cast<double>(c.presentMon.frames));
    c.avgFpsDiffPct = PercentDiff(c.ours.avgFps, c.presentMon.avgFps);
    c.avgDisplayFpsDiffPct = PercentDiff(c.ours.avgDisplayFps, c.presentMon.avgDisplayFps);
    c.p99FrameTimeDiffPct = PercentDiff(c.ours.p99FrameTimeMs, c.presentMon.p99FrameTimeMs);
    c.p99DisplayDiffPct = PercentDiff(c.ours.p99DisplayIntervalMs, c.presentMon.p99DisplayIntervalMs);
    c.match = std::fabs(c.frameCountDiffPct) <= 1.0 && std::fabs(c.avgFpsDiffPct) <= 0.5 &&
        std::fabs(c.avgDisplayFpsDiffPct) <= 0.5 && std::fabs(c.p99FrameTimeDiffPct) <= 2.0 &&
        std::fabs(c.p99DisplayDiffPct) <= 2.0;
    return c;
}

std::wstring ComparisonReport(const PresentMonComparison& c) {
    if (c.presentMon.frames == 0) return L"PresentMon recorded no frames for this game, so there is nothing to compare.";
    if (!c.usable) return L"Flatline has no frames for the time and swap chain PresentMon recorded, so there is nothing to compare.";
    auto row = [](const wchar_t* name, const std::wstring& ours, const std::wstring& theirs, double diff) {
        return std::wstring(L"\n") + name + L": " + ours + L" vs " + theirs + L" (" + (diff >= 0 ? L"+" : L"\u2212") + Fixed(std::abs(diff), 2) + L"%)";
    };
    std::wstring out = c.match ? L"MATCH: Flatline and PresentMon agree" : L"DIFFERENT: Flatline and PresentMon disagree";
    out += L"\nSame " + Fixed(c.presentMon.seconds, 1) + L" s run, swap chain " + Hex(c.presentMon.swapChain) + L".";
    out += L"\nValues are Flatline vs PresentMon.\n";
    out += row(L"Frames", Grouped(c.ours.frames), Grouped(c.presentMon.frames), c.frameCountDiffPct);
    out += row(L"Average fps", Fixed(c.ours.avgFps, 2), Fixed(c.presentMon.avgFps, 2), c.avgFpsDiffPct);
    out += row(L"Display rate", Fixed(c.ours.avgDisplayFps, 2) + L" Hz", Fixed(c.presentMon.avgDisplayFps, 2) + L" Hz", c.avgDisplayFpsDiffPct);
    out += row(L"p99 frame time", Fixed(c.ours.p99FrameTimeMs, 3) + L" ms", Fixed(c.presentMon.p99FrameTimeMs, 3) + L" ms", c.p99FrameTimeDiffPct);
    out += row(L"p99 display", Fixed(c.ours.p99DisplayIntervalMs, 3) + L" ms", Fixed(c.presentMon.p99DisplayIntervalMs, 3) + L" ms", c.p99DisplayDiffPct);
    out += L"\nFlatness: " + Fixed(c.ours.flatnessPct, 1) + L"% vs " + Fixed(c.presentMon.flatnessPct, 1) + L"%\n";
    out += L"\nTolerance: frames 1%, averages 0.5%, p99 2%.";
    return out;
}

} // namespace spikebuster::core
