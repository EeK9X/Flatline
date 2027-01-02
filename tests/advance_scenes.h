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

// A pixel art brawler: a skyline far behind, a brick wall, fighters who strike a new pose every few
// frames. Drawn in big pixels, so everything moves by whole ones: 2, then 3, then 2.
struct Brawler {
    static constexpr int kPixel = 2, kWide = 320, kHigh = 180;
    int fighters = 4;

    static int Div(int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }
    static int Mod(int a, int b) { return a - Div(a, b) * b; }

    static float3 Street(int x, int y, int left, int up) {
        const int wx = x + left, wy = y + up;
        if (wy >= 122) return Mod(wx + wy, 64) < 2 ? float3(0.25f, 0.25f, 0.28f) : float3(0.38f, 0.37f, 0.4f) * (Hash(Div(wx, 3), Div(wy, 2), 13) > 0.93f ? 0.7f : 1.0f);
        const int along = Mod(wx, 150);
        if (wy > 54 && along < 118) {
            if (along > 74 && along < 110 && wy > 72 && wy < 90) return Hash(wx / 3, wy / 3, 11) > 0.5f ? float3(0.95f, 0.8f, 0.2f) : float3(0.7f, 0.1f, 0.15f);
            if (along > 30 && along < 62 && wy > 68) return along % 15 == 1 ? float3(0.7f, 0.7f, 0.7f) : float3(0.15f, 0.2f, 0.3f);
            const int row = Div(wy, 8), brick = wx + (row & 1 ? 8 : 0);
            const float n = Hash(Div(brick, 16), row, 9) * 0.12f;
            return Mod(wy, 8) == 0 || Mod(brick, 16) == 0 ? float3(0.25f, 0.15f, 0.12f) : float3(0.55f + n, 0.3f + n, 0.22f + n);
        }
        const int fx = x + Div(left, 4), fy = y + Div(up, 4), house = Div(fx, 38);
        if (static_cast<float>(fy) < 21 + Hash(house, 0, 3) * 45) return {0.25f, 0.35f, 0.6f};
        if (Mod(fx, 8) > 4 && Mod(fy, 10) > 5 && Hash(Div(fx, 8), Div(fy, 10), 4) > 0.5f) return {0.8f, 0.75f, 0.45f};
        return {0.2f + 0.1f * Hash(house, 1, 3), 0.22f, 0.35f};
    }

    // The camera at `left`, `up`, in big pixels.
    Picture Draw(int frame, int left, int up) const {
        Picture art(kWide, kHigh);
        for (int y = 0; y < kHigh; ++y)
            for (int x = 0; x < kWide; ++x) art.At(x, y) = Street(x, y, left, up);
        for (int k = 0; k < fighters; ++k) {
            const int pose = (frame + 2 * k) / 5 % 4;
            const float cx = kWide * (0.12f + 0.76f * (static_cast<float>(k) + 0.5f) / static_cast<float>(fighters)) + 10 * std::sin(0.05f * static_cast<float>(frame + 40 * k));
            const float cy = kHigh * (0.62f + 0.22f * Hash(k, 1, 20));
            for (int limb = 0; limb < 6; ++limb) {
                const float lx = cx + (Hash(limb + k * 7, pose, 21) - 0.5f) * 34, ly = cy - 34 + static_cast<float>(limb) * 14 + (Hash(limb + k * 7, pose, 22) - 0.5f) * 10, wide = 6 + 5 * Hash(limb, k, 23);
                for (int y = std::max(0, static_cast<int>(ly) - 9); y < std::min(kHigh, static_cast<int>(ly) + 10); ++y)
                    for (int x = std::max(0, static_cast<int>(lx) - 11); x < std::min(kWide, static_cast<int>(lx) + 12); ++x) {
                        const float dx = (static_cast<float>(x) - lx) / wide, dy = (static_cast<float>(y) - ly) / 9, d = dx * dx + dy * dy;
                        if (d < 1) art.At(x, y) = float3(0.3f + 0.7f * Hash(limb, k, 24), 0.3f + 0.7f * Hash(limb, k, 25), 0.3f + 0.7f * Hash(limb, k, 26)) * (d > 0.7f ? 0.08f : dx + dy < 0 ? 0.95f : 0.65f);
                    }
            }
        }
        Picture out(kWide * kPixel, kHigh * kPixel);
        for (int y = 0; y < out.height; ++y)
            for (int x = 0; x < out.width; ++x) out.At(x, y) = art.At(x / kPixel, y / kPixel);
        return out;
    }
};

struct Box { int left, top, right, bottom; };
// A pixel art menu, in which things take steps instead of gliding: a highlight that jumps from one line to the
// next, text that scrolls up in a box with a rim, a fighter who breathes (an arm moves up by two big pixels and
// stays there for a while). EeK saw all three judder in 2.14.
struct PixelMenu {
    static constexpr int kPixel = 4, kWide = 160, kHigh = 104;
    enum Kind { Highlight, Text, Fighter } kind = Highlight;
    double speed = 0.5;          // The text's, in big pixels a frame.
    bool glides = false;         // It moves by the screen's pixels, not by the big ones.
    static constexpr Box kText{44 * kPixel, 24 * kPixel, 148 * kPixel, 84 * kPixel};

    static bool Letter(int x, int y, int line) { return x >= 0 && y >= 0 && y < 7 && x % 6 < 5 && x / 6 % 7 != 6 && Hash(x, y, 100 + line) > 0.45f; }
    static float3 Back(int x, int y) {
        const float n = Hash(x / 3, y / 3, 31);
        return (x + y) % 24 < 2 ? float3(0.2f, 0.25f, 0.45f) : float3(0.08f + 0.08f * n, 0.1f + 0.08f * n, 0.2f + 0.1f * n);
    }

    float3 Color(int px, int py, int frame) const {
        const int x = px / kPixel, y = py / kPixel;
        if (kind == Highlight) {
            const int line = (y - 20) / 16, in = (y - 20) % 16;
            if (x < 20 || x >= 100 || y < 20 || line > 3) return Back(x, y);
            if (x < 80 && Letter(x - 26, in - 3, line)) return {0.95f, 0.95f, 0.95f};
            return in < 13 && line == frame / 20 % 4 ? float3(0.8f, 0.08f, 0.1f) : Back(x, y);
        }
        if (kind == Text) {
            const double moved = glides ? std::floor(speed * frame * kPixel + 1e-6) : kPixel * std::floor(speed * frame + 1e-6);
            if (px < kText.left - 8 || px >= kText.right + 8 || py < kText.top - 8 || py >= kText.bottom + 8) return Back(x, y);
            if (px < kText.left || px >= kText.right || py < kText.top || py >= kText.bottom) return {0.7f, 0.6f, 0.2f};
            const int row = (py - kText.top + static_cast<int>(moved)) / kPixel, line = row / 12;
            return x < 140 - line * 7 % 30 && Letter(x - 48, row % 12, line) ? float3(0.9f, 0.9f, 0.85f) : float3(0.05f, 0.05f, 0.08f);
        }
        constexpr int kBreath[]{0, 1, 2, 1};
        const int up = kBreath[frame / 8 % 4];
        const struct { int left, top, right, bottom, up; float3 color; } parts[]{
            {8, 24, 22, 40, up, {0.95f, 0.8f, 0.65f}}, {30, 42, 39, 64, 2 * up, {0.9f, 0.7f, 0.5f}}, {-9, 42, 0, 64, 2 * up, {0.9f, 0.7f, 0.5f}},
            {0, 40, 30, 68, up, {0.85f, 0.2f, 0.2f}}, {18, 66, 28, 96, 0, {0.2f, 0.3f, 0.8f}}, {2, 66, 12, 96, 0, {0.2f, 0.3f, 0.8f}}};
        for (const auto& p : parts) {
            const int ax = x - 70, ay = y + p.up;
            if (ax < p.left || ax >= p.right || ay < p.top || ay >= p.bottom) continue;
            if (ax == p.left || ax == p.right - 1 || ay == p.top || ay == p.bottom - 1) return {0.05f, 0.05f, 0.05f};
            return p.color * (Hash(ax, ay, p.left) > 0.7f ? 0.65f : 1.0f);
        }
        return Back(x, y);
    }

    Picture Draw(int frame) const {
        Picture out(kWide * kPixel, kHigh * kPixel);
        advancecpu::Rows(out.height, [&](int y) { for (int x = 0; x < out.width; ++x) out.At(x, y) = Color(x, y, frame); });
        return out;
    }
};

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
