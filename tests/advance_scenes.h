// Made-up game pictures whose movement is known exactly, for steady motion's tests:
// what a perfect picture between two game frames would be can be drawn, and compared.
#pragma once

#include "advance_cpu.h"

#include <cmath>
#include <cstdint>

namespace advancescene {

using advancecpu::float2;
using advancecpu::float3;
using advancecpu::Picture;

inline float Hash(int x, int y, int seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + static_cast<uint32_t>(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0xffffff) / 16777215.0f;
}
inline float Noise(float x, float y, int seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    const float tx = (x - fx) * (x - fx) * (3 - 2 * (x - fx)), ty = (y - fy) * (y - fy) * (3 - 2 * (y - fy));
    const float top = Hash(ix, iy, seed) + (Hash(ix + 1, iy, seed) - Hash(ix, iy, seed)) * tx;
    const float low = Hash(ix, iy + 1, seed) + (Hash(ix + 1, iy + 1, seed) - Hash(ix, iy + 1, seed)) * tx;
    return top + (low - top) * ty;
}
inline float Texture(float x, float y, int seed) { return 0.5f * Noise(x / 11, y / 11, seed) + 0.3f * Noise(x / 5, y / 5, seed + 1) + 0.2f * Noise(x / 2.3f, y / 2.3f, seed + 2); }

// A side scroller: a wall far away, the ground, an enemy coming closer, the player
// (stays in the middle while the world goes by), a health bar and some text.
struct Street {
    int width = 480, height = 270;
    float speed = 240;     // The ground's, in pixels a second.
    float light = 1;       // Of the whole picture (a flash).
    int look = 0;          // Another number: another place (a cut).

    float WallSpeed() const { return speed * 0.5f; }

    float3 Color(float x, float y, float t) const {
        if (y > 12 && y < 22 && x > 14 && x < 118) return x < 86 ? float3(0.85f, 0.2f, 0.15f) : float3(0.15f, 0.15f, 0.2f);
        if (y > 28 && y < 42 && x > 14 && x < 158) {   // Text: dots of 2 x 2.
            const int dx = static_cast<int>((x - 14) / 2), dy = static_cast<int>((y - 28) / 2);
            if (dx % 6 < 5 && Hash(dx, dy, 5) > 0.5f) return {1, 1, 0.9f};
        }
        const float px = float(x) - float(width) * 0.45f, py = float(y) - float(height) * 0.66f;
        if (std::fabs(px) < 11 && std::fabs(py) < 26) {
            const float n = 0.6f + 0.4f * Noise(px / 3, py / 3, 7);
            return static_cast<int>((py + 26) / 7) % 2 ? float3(0.2f * n, 0.4f * n, 0.95f * n) : float3(0.95f * n, 0.9f * n, 0.8f * n);
        }
        const float ex = std::fmod(float(x) + speed * 1.4f * t + 3000, 420.0f), ey = float(y) - float(height) * 0.58f;
        if (ex < 34 && ey > 0 && ey < 40) return static_cast<int>(ex / 6 + 1) % 2 ? float3(0.8f, 0.15f, 0.25f) : float3(0.12f, 0.3f, 0.1f);
        if (float(y) > float(height) * 0.8f) {
            const float gx = x + speed * t, n = Texture(gx, y, 3 + look);
            return std::fmod(gx + 9600, 48.0f) < 3 ? float3(0.12f, 0.1f, 0.08f) : float3(0.3f + 0.5f * n, 0.22f + 0.4f * n, 0.15f + 0.2f * n);
        }
        const float wx = x + WallSpeed() * t;
        const float n = Texture(wx, y, 40 + look);
        const bool window = std::fmod(wx + 9600, 40.0f) > 22 && std::fmod(y, 36.0f) > 16;
        return window ? float3(0.75f, 0.7f, 0.4f) : float3(0.2f + 0.35f * n, 0.25f + 0.35f * n, 0.4f + 0.35f * n);
    }

    // As a game hands it over: smooth edges (mixed in light, as graphics cards do), 8 bits a color.
    Picture Draw(double seconds) const {
        Picture out(width, height);
        const float t = static_cast<float>(seconds);
        constexpr int kSmooth = 8;   // Everything moves sideways, so that is where it has to be smooth.
        const auto eight = [this](float v) { return std::round(advancecpu::saturate(std::sqrt(v / kSmooth) * light) * 255) / 255; };
        advancecpu::Rows(height, [&](int y) {
            for (int x = 0; x < width; ++x) {
                float3 sum;
                for (int i = 0; i < kSmooth; ++i) {
                    const float3 c = Color(static_cast<float>(x) + (0.5f + static_cast<float>(i)) / kSmooth, static_cast<float>(y) + 0.5f, t);
                    sum += c * c;
                }
                out.At(x, y) = float3(eight(sum.x), eight(sum.y), eight(sum.z));
            }
        });
        return out;
    }
};

// The motion test's pattern (motion_test.cpp): thin bars on a plain ground and small checkers, in
// three bands at half, full and double `x`. They repeat, so many motions fit: the hardest case.
struct Bars {
    int width = 320, height = 180, bar = 2, spacing = 0;
    int Spacing() const { return spacing ? spacing : width / 8; }
    int BandTop(int band) const { return height / 6 + band * BandHeight(); }
    int BandHeight() const { return (height - height / 6 - height / 12) / 3; }

    double Moved(int band, double x) const { return x * (band == 0 ? 0.5 : band); }
    int BarAt(int band, int number, double x) const {
        return static_cast<int>(std::lround(number * Spacing() + std::fmod(Moved(band, x), static_cast<double>(Spacing()))));
    }

    Picture Draw(double x) const {
        Picture out(width, height);
        for (float3& p : out.px) p = float3(0.16f, 0.16f, 0.17f);
        const auto fill = [&out](int left, int top, int right, int bottom, float v) {
            for (int y = top; y < bottom; ++y)
                for (int i = std::max(0, left); i < std::min(out.width, right); ++i) out.At(i, y) = float3(v, v, v);
        };
        for (int band = 0; band < 3; ++band) {
            const int top = BandTop(band) + BandHeight() / 10, bottom = BandTop(band) + BandHeight() * 9 / 10, checks = 8;
            for (int i = -1; i <= width / Spacing() + 1; ++i) {
                const int left = BarAt(band, i, x);
                fill(left, top + checks, left + bar, bottom, 1);
                fill(left + bar, top + checks, left + 2 * bar, bottom, 0);
            }
            for (int i = -2; i <= width / checks + 2; ++i) {
                const int left = static_cast<int>(std::lround(i * checks + std::fmod(Moved(band, x), 2.0 * checks)));
                fill(left, top, left + checks, top + checks, i & 1 ? 1.0f : 0.0f);
            }
        }
        return out;
    }
};

struct Box { int left, top, right, bottom; };
inline Box Whole(const Picture& p) { return {0, 0, p.width, p.height}; }

// How far two pictures are apart, in dB (higher is closer; 120: the same).
inline double Closeness(const Picture& a, const Picture& b, Box box) {
    double sum = 0;
    for (int y = box.top; y < box.bottom; ++y)
        for (int x = box.left; x < box.right; ++x) {
            const float3 d = a.Clamped(x, y) - b.Clamped(x, y);
            sum += d.x * d.x + d.y * d.y + d.z * d.z;
        }
    const double count = 3.0 * (box.right - box.left) * (box.bottom - box.top);
    return -10 * std::log10(sum / count + 1e-12);
}
inline bool Same(const Picture& a, const Picture& b, Box box) {
    for (int y = box.top; y < box.bottom; ++y)
        for (int x = box.left; x < box.right; ++x) {
            const float3 p = a.Clamped(x, y), q = b.Clamped(x, y);
            if (p.x != q.x || p.y != q.y || p.z != q.z) return false;
        }
    return true;
}

} // namespace advancescene
