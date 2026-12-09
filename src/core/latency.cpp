#include "latency.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace spikebuster::core {

const wchar_t* LatencyMetricName(LatencyMetric metric) {
    switch (metric) {
    case LatencyMetric::Pc: return L"PC latency (Reflex)";
    case LatencyMetric::Input: return L"Input lag";
    case LatencyMetric::Click: return L"Click lag";
    case LatencyMetric::Render: return L"Render lag";
    case LatencyMetric::Present: return L"Display wait";
    default: return L"";
    }
}

// Short tooltips: what it measures, then a line on when it works.
const wchar_t* LatencyMetricTip(LatencyMetric metric) {
    switch (metric) {
    case LatencyMetric::Pc:
        return L"NVIDIA's PC latency, as the NVIDIA app overlay shows it: from your input to the frame reaching the display.\n"
               L"Only in games with NVIDIA Reflex. Needs Measure input lag.";
    case LatencyMetric::Input:
        return L"From Windows reading your mouse or keyboard to the frame that uses it reaching the display.\n"
               L"Move the mouse to measure it (controllers aren't seen). Needs Measure input lag.";
    case LatencyMetric::Click:
        return L"Input lag for mouse clicks only: what you feel when you fire or select.\n"
               L"Click a few times to measure it. Needs Measure input lag.";
    case LatencyMetric::Render:
        return L"From the game starting a frame to that frame reaching the display.\n"
               L"Works in every game at no extra cost. Filters inside the game, such as Phosphor, add to it.";
    case LatencyMetric::Present:
        return L"From the game finishing a frame to it reaching the display.\n"
               L"Rises when another window or overlay makes Windows compose the screen.";
    default: return L"";
    }
}

const wchar_t* LatencyMetricOsdLabel(LatencyMetric metric) {
    switch (metric) {
    case LatencyMetric::Pc: return L"PC LATENCY";
    case LatencyMetric::Input: return L"INPUT LAG";
    case LatencyMetric::Click: return L"CLICK LAG";
    case LatencyMetric::Render: return L"RENDER LAG";
    case LatencyMetric::Present: return L"DISPLAY WAIT";
    default: return L"LATENCY";
    }
}

size_t LatencyMinSamples(LatencyMetric metric) {
    switch (metric) {
    case LatencyMetric::Click: return 3;
    case LatencyMetric::Pc: return 5;
    case LatencyMetric::Input: return 20;
    default: return 30;
    }
}

bool LatencyNeedsInputTracking(LatencyMetric metric) {
    return metric == LatencyMetric::Pc || metric == LatencyMetric::Input || metric == LatencyMetric::Click;
}

double LatencySummary::Value(LatencyMetric m) const {
    const auto i = static_cast<size_t>(m);
    return count[i] >= LatencyMinSamples(m) ? avgMs[i] : -1.0;
}

void LatencyAccumulator::Add(const LatencySample& sample) {
    ++m_frames;
    if (sample.frameMs > 0) { m_frameSum += sample.frameMs; ++m_frameCount; }
    for (size_t i = 0; i < m_sum.size(); ++i)
        if (sample.ms[i] > 0) { m_sum[i] += sample.ms[i]; ++m_count[i]; }
}

void LatencyAccumulator::AddFilterGpu(double ms) {
    if (ms > 0 && ms < 1000) { m_filterSum += ms; ++m_filterCount; }
}

LatencySummary LatencyAccumulator::Summary() const {
    LatencySummary s;
    s.frames = m_frames;
    for (size_t i = 0; i < m_sum.size(); ++i) {
        s.count[i] = m_count[i];
        s.avgMs[i] = m_count[i] ? m_sum[i] / static_cast<double>(m_count[i]) : 0.0;
    }
    if (m_frameCount && m_frameSum > 0) s.avgFps = 1000.0 / (m_frameSum / static_cast<double>(m_frameCount));
    s.filterReadings = m_filterCount;
    s.filterGpuMs = m_filterCount ? m_filterSum / static_cast<double>(m_filterCount) : 0.0;
    return s;
}

namespace {
// Live spans: frames come every few ms, input only while the user moves, clicks rarely.
constexpr double kFrameSpanSeconds = 2.0;
constexpr double kInputSpanSeconds = 5.0;
constexpr double kClickSpanSeconds = 15.0;

double SpanFor(LatencyMetric m) {
    switch (m) {
    case LatencyMetric::Click: return kClickSpanSeconds;
    case LatencyMetric::Input: case LatencyMetric::Pc: return kInputSpanSeconds;
    default: return kFrameSpanSeconds;
    }
}
} // namespace

void LatencyWindow::Add(const LatencySample& sample) {
    if (!m_samples.empty() && sample.qpc + m_frequency < m_samples.back().qpc) m_samples.clear();   // Clock went back: new session.
    m_samples.push_back(sample);
    const double keep = std::max(m_seconds, kClickSpanSeconds);
    const uint64_t span = static_cast<uint64_t>(keep * static_cast<double>(m_frequency));
    while (!m_samples.empty() && m_samples.back().qpc > span && m_samples.front().qpc < m_samples.back().qpc - span) m_samples.pop_front();
}

LatencySummary LatencyWindow::Summary() const {
    LatencySummary s;
    if (m_samples.empty()) return s;
    const uint64_t newest = m_samples.back().qpc;
    std::array<uint64_t, kLatencyMetricCount> from{};
    for (int i = 0; i < kLatencyMetricCount; ++i) {
        const auto span = static_cast<uint64_t>(SpanFor(static_cast<LatencyMetric>(i)) * static_cast<double>(m_frequency));
        from[static_cast<size_t>(i)] = newest > span ? newest - span : 0;
    }
    const uint64_t frameFrom = newest > static_cast<uint64_t>(kFrameSpanSeconds * static_cast<double>(m_frequency))
        ? newest - static_cast<uint64_t>(kFrameSpanSeconds * static_cast<double>(m_frequency)) : 0;
    std::array<double, kLatencyMetricCount> sum{};
    double frameSum = 0;
    size_t frameCount = 0;
    for (auto it = m_samples.rbegin(); it != m_samples.rend(); ++it) {
        if (it->qpc >= frameFrom) {
            ++s.frames;
            if (it->frameMs > 0) { frameSum += it->frameMs; ++frameCount; }
        }
        for (size_t i = 0; i < sum.size(); ++i)
            if (it->qpc >= from[i] && it->ms[i] > 0) { sum[i] += it->ms[i]; ++s.count[i]; }
    }
    for (size_t i = 0; i < sum.size(); ++i) s.avgMs[i] = s.count[i] ? sum[i] / static_cast<double>(s.count[i]) : 0.0;
    if (frameCount && frameSum > 0) s.avgFps = 1000.0 / (frameSum / static_cast<double>(frameCount));
    return s;
}

LatencyMetric OsdLatencyChoice(const LatencySummary& live, LatencyMetric current) {
    for (const auto m : {LatencyMetric::Pc, LatencyMetric::Input, LatencyMetric::Render}) {
        if (m == current) return current;   // Never step down: the row keeps its meaning for the session.
        if (live.Value(m) > 0) return m;
    }
    return current;
}

bool LatencyChangeMatters(double before, double after) {
    if (!(before > 0) || !(after > 0)) return false;
    return std::fabs(after - before) >= std::max(0.5, before * 0.05);
}

std::wstring FormatLatencyMs(double ms) {
    if (!(ms > 0)) return L"—";
    wchar_t text[32]{};
    std::swprintf(text, 32, L"%.1f ms", ms);
    return text;
}

std::wstring FormatLatencyDelta(double before, double after) {
    if (!(before > 0) || !(after > 0)) return L"—";
    const double delta = std::round((after - before) * 10.0) / 10.0;
    wchar_t text[32]{};
    if (delta == 0) return L"±0.0 ms";
    std::swprintf(text, 32, L"%ls%.1f ms", delta > 0 ? L"+" : L"−", std::fabs(delta));
    return text;
}

std::wstring LatencyFairnessNote(const LatencySummary& before, const LatencySummary& after) {
    if (!(before.avgFps > 0) || !(after.avgFps > 0)) return {};
    const double diff = std::fabs(after.avgFps - before.avgFps) / before.avgFps;
    if (diff <= 0.03) return {};
    wchar_t text[200]{};
    std::swprintf(text, 200, L"The frame rate changed (%.0f to %.0f fps), so part of the difference comes from that. "
                             L"A frame cap keeps both sides equal.", before.avgFps, after.avgFps);
    return text;
}

} // namespace spikebuster::core
