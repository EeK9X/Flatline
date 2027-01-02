// Runs steady motion's picture code (core/advance_code.h) on the processor: the
// same source the graphics card gets, with the few names of HLSL it uses.
#pragma once

#include "core/steady_motion.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace advancecpu {

// --- The part of HLSL the code uses ---
struct int2 {
    int x = 0, y = 0;
    int2() = default;
    int2(int a, int b) : x(a), y(b) {}
    explicit int2(const struct float2& v);
};
struct float2 {
    float x = 0, y = 0;
    float2() = default;
    float2(float a, float b) : x(a), y(b) {}
    float2& operator+=(float2 b) { x += b.x; y += b.y; return *this; }
};
inline int2::int2(const float2& v) : x(static_cast<int>(v.x)), y(static_cast<int>(v.y)) {}
struct float3 {
    float x = 0, y = 0, z = 0;
    float3() = default;
    float3(float a, float b, float c) : x(a), y(b), z(c) {}
    float3& operator+=(float3 b) { x += b.x; y += b.y; z += b.z; return *this; }
};
struct float4 {
    float x = 0, y = 0, z = 0, w = 0;
    float4() = default;
    float4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
    float operator[](int i) const { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
};
inline int2 operator+(int2 a, int2 b) { return {a.x + b.x, a.y + b.y}; }
inline int2 operator-(int2 a, int2 b) { return {a.x - b.x, a.y - b.y}; }
inline int2 operator*(int2 a, int b) { return {a.x * b, a.y * b}; }
inline float2 operator+(float2 a, float2 b) { return {a.x + b.x, a.y + b.y}; }
inline float2 operator+(float2 a, float b) { return {a.x + b, a.y + b}; }
inline float2 operator-(float2 a, float2 b) { return {a.x - b.x, a.y - b.y}; }
inline float2 operator-(float2 a, float b) { return {a.x - b, a.y - b}; }
inline float2 operator*(float2 a, float b) { return {a.x * b, a.y * b}; }
inline float2 operator/(float2 a, float b) { return {a.x / b, a.y / b}; }
inline float3 operator+(float3 a, float3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline float3 operator-(float3 a, float3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float3 operator*(float3 a, float b) { return {a.x * b, a.y * b, a.z * b}; }
inline float3 operator*(float3 a, float3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline float3 operator/(float3 a, float b) { return {a.x / b, a.y / b, a.z / b}; }
inline float abs(float a) { return std::fabs(a); }
inline float2 abs(float2 a) { return {std::fabs(a.x), std::fabs(a.y)}; }
inline float3 abs(float3 a) { return {std::fabs(a.x), std::fabs(a.y), std::fabs(a.z)}; }
inline float min(float a, float b) { return a < b ? a : b; }
inline float max(float a, float b) { return a > b ? a : b; }
inline float2 min(float2 a, float2 b) { return {min(a.x, b.x), min(a.y, b.y)}; }
inline float2 max(float2 a, float2 b) { return {max(a.x, b.x), max(a.y, b.y)}; }
inline float3 min(float3 a, float3 b) { return {min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)}; }
inline float3 max(float3 a, float3 b) { return {max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)}; }
inline float length(float2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float clamp(float a, float lo, float hi) { return min(max(a, lo), hi); }
inline float saturate(float a) { return min(max(a, 0.0f), 1.0f); }
inline float3 sqrt(float3 a) { return {std::sqrt(a.x), std::sqrt(a.y), std::sqrt(a.z)}; }
inline float3 pow(float3 a, float3 b) { return {std::pow(a.x, b.x), std::pow(a.y, b.y), std::pow(a.z, b.z)}; }
inline float2 floor(float2 a) { return {std::floor(a.x), std::floor(a.y)}; }
inline float frac(float a) { return a - std::floor(a); }
inline float2 lerp(float2 a, float2 b, float t) { return a + (b - a) * t; }
inline float3 lerp(float3 a, float3 b, float t) { return a + (b - a) * t; }

struct Picture {
    int width = 0, height = 0;
    std::vector<float3> px;
    Picture() = default;
    Picture(int w, int h) : width(w), height(h), px(static_cast<size_t>(w) * h) {}
    float3& At(int x, int y) { return px[static_cast<size_t>(y) * width + x]; }
    const float3& Clamped(int x, int y) const { return px[static_cast<size_t>(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)]; }
    // As a texture sampler with clamped edges: `at` in pixels, centers at .5.
    float3 Linear(float2 at) const {
        const float fx = std::floor(at.x - 0.5f), fy = std::floor(at.y - 0.5f);
        const int x = static_cast<int>(fx), y = static_cast<int>(fy);
        const float tx = at.x - 0.5f - fx, ty = at.y - 0.5f - fy;
        return lerp(lerp(Clamped(x, y), Clamped(x + 1, y), tx), lerp(Clamped(x, y + 1), Clamped(x + 1, y + 1), tx), ty);
    }
};

template <class T>
struct Grid {
    int width = 0, height = 0;
    std::vector<T> px;
    void Size(int w, int h) { width = w; height = h; px.assign(static_cast<size_t>(w) * h, {}); }
    const T& Clamped(int x, int y) const { return px[static_cast<size_t>(std::clamp(y, 0, height - 1)) * width + std::clamp(x, 0, width - 1)]; }
};
using Gray = Grid<float2>;    // One level: the gray and how much of it isn't Still.
using Plane = Grid<float>;
using Field = Grid<float4>;

inline void Rows(int rows, const std::function<void(int)>& row) {
    const int count = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    std::vector<std::thread> threads;
    for (int t = 0; t < count; ++t) threads.emplace_back([&, t] { for (int y = t; y < rows; y += count) row(y); });
    for (auto& t : threads) t.join();
}

#undef FL_CODE
#define FL_CODE(name, ...) __VA_ARGS__
#define FL_LOOP

// The passes, with what each block of the code needs. One object per stream of frames.
class Advance {
public:
    static constexpr int kLevels = 5;
    float scale = 1;
    double smallHeight = 540;
    static constexpr float Curve = 2;   // The scenes are drawn as SDR.

    // A new game frame: everything that runs once per frame. `afterHitch`: AdvanceClock::AfterHitch.
    void Frame(const Picture& frame, bool afterHitch = false) {
        m_before = std::move(m_now);
        m_now = frame;
        std::swap(m_grayBefore, m_grayNow);
        std::swap(m_wasStill, m_still);
        std::swap(m_pastFlow, m_flow);
        scale = static_cast<float>(std::max(1L, std::lround(frame.height / smallHeight)));
        MakeGray();
        const bool first = m_before.px.empty() || m_before.width != m_now.width || m_before.height != m_now.height;
        if (first) { m_before = m_now; m_grayBefore = m_grayNow; }
        const int cw = (m_grayNow[0].width + 3) / 4, ch = (m_grayNow[0].height + 3) / 4;
        if (first) { m_pastFlow.Size(cw, ch); for (float4& c : m_pastFlow.px) c.z = 2; m_wasStill = Plane{m_now.width, m_now.height, std::vector<float>(m_now.px.size())}; }
        for (int level = kLevels - 1; level >= 0; --level) {
            Field out;
            out.Size((m_grayNow[level].width + 3) / 4, (m_grayNow[level].height + 3) / 4);
            Rows(out.height, [&](int y) { for (int x = 0; x < out.width; ++x) out.px[static_cast<size_t>(y) * out.width + x] = MatchCell(int2(x, y), level, kLevels - 1); });
            m_raw = std::move(out);
        }
        CellsWide = cw; CellsHigh = ch;
        if (scale > 1.5f) {
            Field out;
            out.Size(cw, ch);
            Rows(ch, [&](int y) { for (int x = 0; x < cw; ++x) out.px[static_cast<size_t>(y) * cw + x] = RefineCell(int2(x, y)); });
            m_raw = std::move(out);
        }
        m_follow = FollowShare();
        m_flow.Size(cw, ch);
        Rows(ch, [&](int y) { for (int x = 0; x < cw; ++x) m_flow.px[static_cast<size_t>(y) * cw + x] = SettleCell(int2(x, y)); });
        if (first) for (float4& c : m_flow.px) c = float4(0, 0, 2, 0);   // As SteadyDrawing::Compare: nothing is known yet.
        m_torn = TornShare();
        m_asIs = afterHitch && m_torn > spikebuster::core::kTornMost;
        m_still = Plane{m_now.width, m_now.height, std::vector<float>(m_now.px.size())};
        Rows(m_now.height, [&](int y) { for (int x = 0; x < m_now.width; ++x) m_still.px[static_cast<size_t>(y) * m_now.width + x] = StillPixel(int2(x, y)); });
    }
    // One refresh.
    Picture Show(float advance) {
        if (m_asIs) advance = 0;
        for (auto& f : m_land) f.Size(m_flow.width, m_flow.height);
        Rows(m_flow.height, [&](int y) {
            for (int x = 0; x < m_flow.width; ++x) {
                const Landing l = LandCell(int2(x, y), advance);
                const size_t i = static_cast<size_t>(y) * m_flow.width + x;
                m_land[0].px[i] = l.a; m_land[1].px[i] = l.b; m_land[2].px[i] = l.c;
            }
        });
        Picture out(m_now.width, m_now.height);
        Rows(out.height, [&](int y) { for (int x = 0; x < out.width; ++x) out.At(x, y) = ShowPixel(int2(x, y), advance); });
        return out;
    }
    const Field& FlowField() const { return m_flow; }
    const Field& LandField(int i) const { return m_land[i]; }
    float FollowNow() const { return m_follow; }
    float TornNow() const { return m_torn; }
    const Plane& StillPlane() const { return m_still; }

private:
    float2 GrayNow(int level, int2 p) const { return m_grayNow[level].Clamped(p.x, p.y); }
    float2 GrayBefore(int level, float2 p) const {
        const float fx = std::floor(p.x), fy = std::floor(p.y);
        const int x = static_cast<int>(fx), y = static_cast<int>(fy);
        const float tx = p.x - fx, ty = p.y - fy;
        const Gray& g = m_grayBefore[level];
        return lerp(lerp(g.Clamped(x, y), g.Clamped(x + 1, y), tx), lerp(g.Clamped(x, y + 1), g.Clamped(x + 1, y + 1), tx), ty);
    }
    float2 ParentFlow(int2 c) const { const auto& f = m_raw.Clamped(c.x, c.y); return {f.x, f.y}; }
    float2 PastFlow(float2 c) const { const auto& f = m_pastFlow.Clamped(static_cast<int>(c.x), static_cast<int>(c.y)); return {f.x, f.y}; }
    float4 PastCell(int2 c) const { return m_pastFlow.Clamped(c.x, c.y); }
    float4 RawFlow(int2 c) const { return m_raw.Clamped(c.x, c.y); }
    float4 Flow(int2 c) const { return m_flow.Clamped(c.x, c.y); }
    float4 Flow1(int2 c) const { return m_land[0].Clamped(c.x, c.y); }
    float4 Flow2(int2 c) const { return m_land[1].Clamped(c.x, c.y); }
    float4 Flow3(int2 c) const { return m_land[2].Clamped(c.x, c.y); }
    float3 Now(float2 p) const { return m_now.Linear(p); }
    float3 Before(float2 p) const { return m_before.Linear(p); }
    float3 Texel(int2 p, bool before) const { return (before ? m_before : m_now).Clamped(p.x, p.y); }
    float Follow() const { return m_follow; }
    float Still(int2 p) const { return m_still.Clamped(p.x, p.y); }
    float WasStill(int2 p) const { return m_wasStill.Clamped(p.x, p.y); }

#include "core/advance_code.h"

    void MakeGray() {
        m_grayNow.assign(kLevels, {});
        const int s = static_cast<int>(scale);
        Gray& g = m_grayNow[0];
        g.width = std::max(1, m_now.width / s); g.height = std::max(1, m_now.height / s);
        g.px.resize(static_cast<size_t>(g.width) * g.height);
        const bool still = m_wasStill.width == m_now.width && m_wasStill.height == m_now.height;
        for (int y = 0; y < g.height; ++y)
            for (int x = 0; x < g.width; ++x) {
                float sum = 0, moves = 0;
                for (int j = 0; j < s; ++j) for (int i = 0; i < s; ++i) {
                    const auto& c = m_now.Clamped(x * s + i, y * s + j);
                    sum += 0.299f * c.x + 0.587f * c.y + 0.114f * c.z;
                    moves += still && m_wasStill.Clamped(x * s + i, y * s + j) > 0.7f ? 0.0f : 1.0f;
                }
                g.px[static_cast<size_t>(y) * g.width + x] = float2(sum, moves) / static_cast<float>(s * s);
            }
        for (int l = 1; l < kLevels; ++l) {
            const Gray& f = m_grayNow[l - 1];
            Gray& t = m_grayNow[l];
            t.width = std::max(1, f.width / 2); t.height = std::max(1, f.height / 2);
            t.px.resize(static_cast<size_t>(t.width) * t.height);
            for (int y = 0; y < t.height; ++y)
                for (int x = 0; x < t.width; ++x)
                    t.px[static_cast<size_t>(y) * t.width + x] = (f.Clamped(2 * x, 2 * y) + f.Clamped(2 * x + 1, 2 * y) + f.Clamped(2 * x, 2 * y + 1) + f.Clamped(2 * x + 1, 2 * y + 1)) / 4;
        }
    }

    Picture m_now, m_before;
    std::vector<Gray> m_grayNow, m_grayBefore;
    Field m_raw, m_flow, m_pastFlow, m_land[3];
    Plane m_still, m_wasStill;
    int CellsWide = 0, CellsHigh = 0;
    float m_follow = 1;
    float m_torn = 0;
    bool m_asIs = false;
};

} // namespace advancecpu
