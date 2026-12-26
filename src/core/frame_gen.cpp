#include "frame_gen.h"

#include "limiter_store.h"
#include "upscaler.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace spikebuster::core {
namespace {

constexpr double kWindowSeconds = 1.0;
constexpr double kKeepSeconds = 3.0;
constexpr size_t kMinFrames = 4;          // Fewer in the window say too little.
constexpr double kStaleSeconds = 0.4;     // A stream that ended this long before the window's end has stopped.
// Generated frames add a whole present per few real ones; less than this over the real rate is noise.
constexpr double kMinRatio = 1.10;
// Above any multiplier in use (6x), the markers don't stand for the frames: a loading screen, a video.
constexpr double kMaxRatio = 8.5;
// With the game's DLLs unknown, only a clear surplus counts as frame generation.
constexpr double kMinRatioUnreadable = 1.5;

std::wstring FileOf(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return LowerName(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

uint32_t ToolFromFile(const std::wstring& file) {
    if (file == L"nvngx_dlssg.dll" || file == L"sl.dlss_g.dll") return kFrameGenDlss;
    if (file == L"libxess_fg.dll") return kFrameGenXess;
    if (file == L"nvpresent64.dll") return kFrameGenSmoothMotion;
    // FSR 3.1's one DLL does upscaling and frame generation; later SDKs have one for each.
    if (file == L"amd_fidelityfx_dx12.dll" || file == L"amd_fidelityfx_vk.dll") return kFrameGenFsr;
    if ((file.rfind(L"amd_fidelityfx", 0) == 0 || file.rfind(L"ffx_", 0) == 0) &&
        (Has(file, L"framegeneration") || Has(file, L"frameinterpolation"))) return kFrameGenFsr;
    return 0;
}

// Frames a second of sorted times, from the first to the last so the window's edges don't count; 0 for too few.
double RateOf(const std::vector<uint64_t>& times, double frequency) {
    if (times.size() < kMinFrames || times.back() <= times.front()) return 0;
    return static_cast<double>(times.size() - 1) * frequency / static_cast<double>(times.back() - times.front());
}

} // namespace

bool IsFrameGenModuleName(const std::wstring& fileLower) { return ToolFromFile(fileLower) != 0; }

uint32_t FrameGenToolsFromModules(const std::vector<std::wstring>& modules) {
    uint32_t tools = 0;
    for (const auto& path : modules) {
        tools |= ToolFromFile(FileOf(path));
        if (DriverDlssFeature(path) == DriverDlss::FrameGeneration) tools |= kFrameGenDlss;   // The driver's own newer copy.
    }
    return tools;
}

namespace {
long long GeneratedWhole(const FrameGenRates& rates) {
    return rates.Generating() ? std::max(0LL, std::llround(rates.shownFps) - std::llround(rates.realFps)) : 0;
}

std::wstring MultiplierText(double multiplier) {
    std::wstring step = std::to_wstring(std::llround(multiplier));
    if (std::abs(multiplier - std::round(multiplier)) > 0.12) {
        const long long tenths = std::llround(multiplier * 10);
        step = std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10);
    }
    return step + L"x";
}
} // namespace

std::wstring GeneratedFpsText(const FrameGenRates& rates) {
    if (!rates.known) return {};
    const long long generated = GeneratedWhole(rates);
    return generated ? L"+" + std::to_wstring(generated) + L" (" + MultiplierText(rates.Multiplier()) + L")" : L"0";
}

std::wstring TotalFpsText(const FrameGenRates& rates) {
    return rates.Generating() && rates.addedOutside ? std::to_wstring(std::llround(rates.shownFps)) : std::wstring();
}

void FrameGenMeter::Reset() {
    m_newest = m_newestPresent = 0;
    m_presents.clear();
    m_events.clear();
}

void FrameGenMeter::Trim(uint64_t newest) {
    m_newest = std::max(m_newest, newest);
    const auto keep = static_cast<uint64_t>(kKeepSeconds * static_cast<double>(m_frequency));
    for (auto* list : {&m_presents, &m_events})
        while (!list->empty() && list->front().qpc + keep < m_newest) list->pop_front();
}

void FrameGenMeter::AddPresent(uint64_t qpc, uint64_t swapChain) {
    m_presents.push_back({qpc, swapChain, FrameGenEventKind::OtherPresent});
    m_newestPresent = std::max(m_newestPresent, qpc);
    Trim(qpc);
}

void FrameGenMeter::AddEvent(const FrameGenEvent& event) {
    m_events.push_back(event);
    Trim(event.qpc);
}

FrameGenRates FrameGenMeter::Rates(uint32_t tools) const {
    FrameGenRates rates;
    if (m_presents.empty()) return rates;
    const double frequency = static_cast<double>(m_frequency);
    // Markers arrive at once and presents only when shown: both are counted up to the newest present.
    uint64_t end = 0;
    for (const auto& present : m_presents) end = std::max(end, present.qpc);
    const auto window = static_cast<uint64_t>(kWindowSeconds * frequency);
    const uint64_t begin = end > window ? end - window : 0;
    const auto stale = static_cast<uint64_t>(kStaleSeconds * frequency);
    auto inside = [&](uint64_t qpc) { return qpc > begin && qpc <= end; };

    // The busiest swap chain of each program: the game's picture, not its launcher's or its video player's.
    auto busiest = [&](const std::deque<FrameGenEvent>& list, FrameGenEventKind kind) {
        std::map<uint64_t, std::vector<uint64_t>> chains;
        for (const auto& e : list) if (e.kind == kind && inside(e.qpc)) chains[e.value].push_back(e.qpc);
        std::vector<uint64_t> best;
        for (auto& [chain, times] : chains) if (times.size() > best.size()) best = std::move(times);
        std::sort(best.begin(), best.end());
        return best;
    };
    const double presented = RateOf(busiest(m_presents, FrameGenEventKind::OtherPresent), frequency);
    if (presented <= 0) return rates;

    // The game's frame numbers. A number counts once, however often a marker repeats it.
    auto numbered = [&](FrameGenEventKind kind) {
        std::set<uint64_t> numbers;
        std::vector<uint64_t> times;
        for (const auto& e : m_events)
            if (e.kind == kind && inside(e.qpc) && numbers.insert(e.value).second) times.push_back(e.qpc);
        std::sort(times.begin(), times.end());
        if (!times.empty() && times.back() + stale < end) times.clear();
        return times;
    };
    double marked = 0;
    for (const auto kind : {FrameGenEventKind::MarkerPresent, FrameGenEventKind::MarkerRender, FrameGenEventKind::MarkerSimulation})
        if (marked = RateOf(numbered(kind), frequency); marked > 0) break;

    std::vector<uint64_t> typedReal, typedGenerated, driverFrames;
    for (const auto& e : m_events) {
        if (!inside(e.qpc)) continue;
        if (e.kind == FrameGenEventKind::TypedPresent) {
            if (IsGeneratedFrameType(e.value)) typedGenerated.push_back(e.qpc);
            else if (e.value == kFrameTypeOriginal) typedReal.push_back(e.qpc);
        } else if (e.kind == FrameGenEventKind::DriverFrame && e.value == kFrameTypeFluidMotion) {
            driverFrames.push_back(e.qpc);
        }
    }
    for (auto* times : {&typedReal, &typedGenerated, &driverFrames}) std::sort(times->begin(), times->end());
    auto current = [&](const std::vector<uint64_t>& times) { return times.size() >= kMinFrames && times.back() + stale >= end; };

    // Inside the game: how many of its presents it drew.
    const uint32_t inGame = tools & (kFrameGenDlss | kFrameGenFsr | kFrameGenXess | kFrameGenSmoothMotion);
    const double needed = inGame ? kMinRatio : (tools & kFrameGenUnreadable) ? kMinRatioUnreadable : 0;
    if (current(typedGenerated)) {
        // The rest are the game's, whether the library names those too or only the generated ones.
        const double real = current(typedReal) ? RateOf(typedReal, frequency) : presented - RateOf(typedGenerated, frequency);
        rates.known = real > 0;
        rates.realFps = std::min(presented, real);
    } else if (current(typedReal)) {
        rates.known = true;
        rates.realFps = presented;
    } else if (marked > 0 && needed > 0 && presented >= marked * needed) {
        rates.known = presented <= marked * kMaxRatio;
        rates.realFps = marked;
    } else if (marked > 0 || !(tools & (kFrameGenDlss | kFrameGenFsr | kFrameGenSmoothMotion | kFrameGenUnreadable))) {
        // Markers that match the presents, or nothing here that works without a trace: every present is real.
        rates.known = true;
        rates.realFps = presented;
    }
    if (!rates.known) return {};

    // On top of the game: the driver's frames, or the other program's window in its place.
    rates.shownFps = presented;
    if (current(driverFrames)) rates.shownFps += RateOf(driverFrames, frequency);
    if (tools & kFrameGenLossless) {
        const auto other = busiest(m_events, FrameGenEventKind::OtherPresent);
        const double shown = RateOf(other, frequency);
        // Scaling alone presents each game frame once: no more frames than the game's.
        if (shown >= presented * kMinRatio && other.back() + stale >= end) rates.shownFps = shown;
    }
    rates.addedOutside = rates.shownFps > presented;
    return rates;
}

std::wstring FrameGenSummaryText(const FrameGenSummary& summary) {
    if (summary.samples && !summary.found) return L"None found";
    if (!summary.known) return L"\u2014";
    if (summary.generatingPct <= 0) return L"Not used";
    const auto rates = summary.Rates();
    const long long generated = GeneratedWhole(rates);
    return std::to_wstring(std::llround(rates.realFps)) + L" / " + std::to_wstring(generated) +
           (generated ? L" \u00B7 " + MultiplierText(rates.Multiplier()) : L"");
}

void FrameGenHistory::Add(uint64_t qpc, FrameGenRates rates, uint32_t tools) {
    if (!qpc || (!m_samples.empty() && qpc <= m_samples.back().qpc)) return;
    const bool found = tools != 0 || rates.Generating();
    if (!found) rates = {};
    m_samples.push_back({qpc, rates, found});
}

FrameGenSummary FrameGenHistory::Recent(double seconds, uint64_t qpcFrequency) const {
    if (m_samples.empty()) return {};
    const auto back = static_cast<uint64_t>(seconds * static_cast<double>(qpcFrequency));
    return SummaryFrom(m_samples.back().qpc > back ? m_samples.back().qpc - back + 1 : 0);
}

FrameGenSummary FrameGenHistory::SummaryFrom(uint64_t qpc) const {
    FrameGenSummary s;
    size_t known = 0, generating = 0, stray = 0;
    FrameGenRates off, generated;   // Sums.
    // One reading on its own is a loading screen or a hitch: frame generation runs for longer.
    auto generatingAt = [&](size_t i) { return i < m_samples.size() && m_samples[i].rates.Generating(); };
    for (size_t i = m_samples.size(); i-- > 0 && m_samples[i].qpc >= qpc;) {
        const auto& rates = m_samples[i].rates;
        ++s.samples;
        s.found = s.found || m_samples[i].found;
        if (!rates.known) continue;
        ++known;
        const bool on = rates.Generating();
        if (on && !(i > 0 && generatingAt(i - 1)) && !generatingAt(i + 1)) { ++stray; continue; }
        auto& sums = on ? generated : off;
        sums.realFps += rates.realFps;
        sums.shownFps += rates.shownFps;
        if (on) ++generating;
    }
    s.known = known > 0 && known * 2 >= s.samples;
    if (!s.known) return s;
    // Under 1% of the time the average would speak for almost nothing of the session.
    const bool used = generating > 0 && generating * 100 >= s.samples;
    const size_t count = used ? generating : known - generating - stray;
    if (!count) { s.known = false; return s; }
    if (used) s.generatingPct = 100.0 * static_cast<double>(generating) / static_cast<double>(s.samples);
    const auto& sums = used ? generated : off;
    s.realFps = sums.realFps / static_cast<double>(count);
    s.shownFps = sums.shownFps / static_cast<double>(count);
    return s;
}

const FrameGenSample* FrameGenSampleAt(const std::vector<FrameGenSample>& samples, uint64_t qpc, uint64_t qpcFrequency) {
    const auto it = std::lower_bound(samples.begin(), samples.end(), qpc, [](const FrameGenSample& s, uint64_t at) { return s.qpc < at; });
    // Half a second of slack: the readings come from a timer, not on the exact second.
    return it != samples.end() && it->qpc - qpc <= qpcFrequency + qpcFrequency / 2 ? &*it : nullptr;
}

} // namespace spikebuster::core
