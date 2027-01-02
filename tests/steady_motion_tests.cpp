// Steady motion (1.97): the picture math the graphics card runs (core/advance_code.h),
// run here on the processor over pictures whose movement is known, and its timing
// (core::AdvanceClock) in simulated games.
#include "check.h"

#include "advance_scenes.h"
#include "refresh_sim.h"
#include "core/refresh_pacing.h"
#include "core/steady_motion.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace advancescene;
using advancecpu::Advance;
using spikebuster::core::AdvanceClock;
using spikebuster::core::DisplayPacedMotion;
using spikebuster::core::kTornMost;

namespace {

constexpr double kFps = 60;
// Pixels a second: whole pixels from frame to frame, and never whole ones (as in a real game).
constexpr float kSpeeds[]{240, 250, 500};
constexpr Box kHealthBar{14, 12, 118, 22};

// The text's own pixels (the game shows between the letters).
int WrongPixels(const Picture& shown, const Picture& truth, Box box) {
    int wrong = 0;
    for (int y = box.top; y < box.bottom; ++y)
        for (int x = box.left; x < box.right; ++x) {
            const float3 off = shown.Clamped(x, y) - truth.Clamped(x, y);
            if (std::max({std::fabs(off.x), std::fabs(off.y), std::fabs(off.z)}) > 0.01f) ++wrong;
        }
    return wrong;
}

int WrongTextPixels(const Picture& shown, const Picture& truth) {
    int wrong = 0;
    for (int y = 28; y < 42; ++y)
        for (int x = 14; x < 158; ++x) {
            const float3 t = truth.Clamped(x, y), s = shown.Clamped(x, y);
            if (t.x == 1 && t.y == 1 && (s.x != t.x || s.y != t.y || s.z != t.z)) ++wrong;
        }
    return wrong;
}

// `frames` frames of a scene, the last one at `last` frame intervals.
void Play(Advance& advance, const Street& scene, int last, int frames = 6) {
    for (int f = last - frames + 1; f <= last; ++f) advance.Frame(scene.Draw(1 + f / kFps));
}

// What an eye that follows something moving `perSecond` pixels a second sees of the
// refreshes `shown`: each stays on the retina's moving picture for one refresh.
Picture Seen(const std::vector<Picture>& shown, float perSecond, double hz, double lit = 1) {
    Picture out(shown[0].width, shown[0].height);
    constexpr int kParts = 6;
    const float weight = 1.0f / static_cast<float>(shown.size() * kParts);
    for (size_t k = 0; k < shown.size(); ++k)
        for (int i = 0; i < kParts; ++i) {
            const double t = (static_cast<double>(k) + (i + 0.5) / kParts * lit) / hz;
            advancecpu::Rows(out.height, [&](int y) {
                for (int x = 0; x < out.width; ++x)
                    out.At(x, y) += shown[k].Linear(float2(static_cast<float>(x) + 0.5f + perSecond * static_cast<float>(t), static_cast<float>(y) + 0.5f)) * weight;
            });
        }
    return out;
}

struct GameFrame { double world, handed, ready; };   // Milliseconds.
struct Timing { double asIs = 0, steady = 0, behindAsIs = 0, behindSteady = 0, back = 0; };

// Shows a game's frames on a display and measures how far what is shown strays from
// even motion (ms, against the average around it) and how old it is.
Timing Simulate(const std::vector<GameFrame>& game, double hz) {
    const double refresh = 1000 / hz;
    AdvanceClock clock;
    clock.Reset(1000);
    std::vector<double> asIs, steady;
    size_t next = 0;
    int back = 0;
    for (double t = 100; t < game.back().ready - 200; t += refresh) {
        double own = 0;
        bool fresh = false;
        while (next < game.size() && game[next].ready <= t - 1.75) { own = clock.Stamp(game[next++].handed); fresh = true; }
        if (fresh) clock.Take(own, false);
        if (next < 2) continue;
        const double advance = clock.For(t, refresh);
        const GameFrame& now = game[next - 1];
        const double shown = now.world + advance * (now.world - game[next - 2].world) - t;
        if (t < 1000) continue;
        if (!steady.empty() && shown + refresh < steady.back() - 0.05) ++back;
        steady.push_back(shown);
        asIs.push_back(now.world - t);
    }
    const auto stray = [&](const std::vector<double>& v) {
        const size_t reach = static_cast<size_t>(100 / refresh);
        double sum = 0;
        int count = 0;
        for (size_t i = reach; i + reach < v.size(); ++i, ++count) {
            double mean = 0;
            for (size_t k = i - reach; k < i + reach; ++k) mean += v[k];
            mean /= static_cast<double>(2 * reach);
            sum += (v[i] - mean) * (v[i] - mean);
        }
        return std::sqrt(sum / count);
    };
    const auto behind = [](const std::vector<double>& v) { double sum = 0; for (double x : v) sum -= x; return sum / static_cast<double>(v.size()); };
    return {stray(asIs), stray(steady), behind(asIs), behind(steady), static_cast<double>(back) / static_cast<double>(steady.size())};
}

std::vector<GameFrame> Limited(double fps, double wobble, uint32_t seed = 5) {
    std::mt19937 random(seed);
    std::normal_distribution<double> late(0, wobble);
    std::vector<GameFrame> out;
    for (double t = 0; t < 12000; t += 1000 / fps) {
        const double handed = t + 4 + std::fabs(late(random));
        out.push_back({t, handed, handed + 4});
    }
    return out;
}

std::vector<GameFrame> Free(double low, double high, double noise) {
    std::mt19937 random(7);
    std::normal_distribution<double> off(0, noise);
    std::vector<GameFrame> out;
    double t = 0, phase = 0;
    while (t < 12000) {
        phase += 0.01;
        const double frame = std::max(3.0, 1000 / ((low + high) / 2 + (high - low) / 2 * std::sin(phase)) * (1 + off(random)));
        out.push_back({t, t + frame, t + frame + 3});
        t += frame;
    }
    return out;
}

} // namespace

TEST(SteadyMotionShowsAFrameUnchangedOnItsRefresh) {
    Advance advance;
    Street scene;
    Play(advance, scene, 6);
    const Picture now = scene.Draw(1 + 6 / kFps);
    CHECK(Same(advance.Show(0), now, Whole(now)));
}

TEST(SteadyMotionDrawsWhatTheGameWouldHave) {
    for (float speed : kSpeeds) {
        Advance advance;
        Street scene;
        scene.speed = speed;
        Play(advance, scene, 10, 10);
        const Picture now = scene.Draw(1 + 10 / kFps);
        for (float part : {0.25f, 0.5f, 0.75f}) {
            const Picture truth = scene.Draw(1 + (10 + part) / kFps);
            const Picture shown = advance.Show(part);
            const double got = Closeness(shown, truth, Whole(truth)), held = Closeness(now, truth, Whole(truth));
            printf("  %.0f pixels a second, %.2f of a frame on: %.1f dB, the frame as it is %.1f dB\n", static_cast<double>(speed), static_cast<double>(part), got, held);
            CHECK(got > held + 7);
            CHECK(got > 24);
            CHECK(WrongPixels(shown, truth, kHealthBar) <= 10);   // Of 1,040: one column, for a moment.
            CHECK(WrongTextPixels(shown, truth) <= 4);   // Of about 500.
        }
    }
}

TEST(SteadyMotionLeavesAStillPictureAlone) {
    Street scene;
    scene.speed = 0;
    const Picture still = scene.Draw(1);
    Picture gray(320, 180);
    for (auto& p : gray.px) p = float3(0.5f, 0.5f, 0.5f);
    for (const Picture* picture : {&still, static_cast<const Picture*>(&gray)}) {
        Advance advance;
        for (int f = 0; f < 4; ++f) advance.Frame(*picture);
        for (float part : {-0.5f, 0.3f, 1.25f}) CHECK(Same(advance.Show(part), *picture, Whole(*picture)));
    }
}

TEST(SteadyMotionShowsCutsAndFlashesAsTheyAre) {
    Street scene;
    Street other = scene;
    other.look = 100;
    other.speed = -400;
    Street flash = scene;
    flash.light = 1.6f;
    for (const Street& next : {other, flash}) {
        Advance advance;
        Play(advance, scene, 5);
        const Picture now = next.Draw(1 + 6 / kFps);
        advance.Frame(now);
        CHECK(Same(advance.Show(0.7f), now, Whole(now)));
        // And it goes on from there.
        advance.Frame(next.Draw(1 + 7 / kFps));
        advance.Frame(next.Draw(1 + 8 / kFps));
        const Picture truth = next.Draw(1 + 8.5 / kFps);
        CHECK(Closeness(advance.Show(0.5f), truth, Whole(truth)) > Closeness(advance.Show(0), truth, Whole(truth)) + 5);
    }
}

TEST(SteadyMotionLooksLikeTheDisplaysOwnRate) {
    for (float speed : kSpeeds) {
        constexpr double kHz = 120;
        Street scene;
        scene.speed = speed;
        const Box ground{40, 222, 380, 266};
        Advance advance;
        Play(advance, scene, 6);
        std::vector<Picture> asIs, steady, real;
        for (int k = 0; k < 4; ++k) {
            if (k == 2) advance.Frame(scene.Draw(1 + 7 / kFps));
            asIs.push_back(advance.Show(0));
            steady.push_back(advance.Show(k % 2 ? 0.5f : 0.0f));
            real.push_back(scene.Draw(1 + 6 / kFps + k / kHz));
        }
        const Picture seenReal = Seen(real, -scene.speed, kHz);
        const double plain = Closeness(Seen(asIs, -scene.speed, kHz), seenReal, ground);
        const double ours = Closeness(Seen(steady, -scene.speed, kHz), seenReal, ground);
        printf("  %.0f pixels a second, against real 120 fps: as is %.1f dB, steady motion %.1f dB\n", static_cast<double>(speed), plain, ours);
        CHECK(ours > plain + 10);
    }
}

TEST(SteadyMotionNeverPulses) {
    for (float speed : kSpeeds) {
        // Every refresh of a second at 144 Hz: the whole picture's light, and each part's.
        constexpr double kHz = 144;
        Street scene;
        scene.speed = speed;
        Advance advance;
        Play(advance, scene, 5);
        int frame = 5;
        // The furthest from the true light: the whole picture, and any 48 x 45 part of it. Without the
        // sides, where the game's frame can't show yet what comes in next.
        struct Light { double whole = 0, part = 0; } asIs, steady, strobed;
        const auto look = [](Light& worst, const Picture& shown, const Picture& truth, double share) {
            double whole = 0, wholeTruth = 0;
            for (int by = 0; by + 45 <= shown.height; by += 45)
                for (int bx = 0; bx + 48 <= shown.width; bx += 48) {
                    double a = 0, b = 0;
                    for (int y = by; y < by + 45; ++y)
                        for (int x = bx; x < bx + 48; ++x) {
                            const double s = shown.Clamped(x, y).y, w = truth.Clamped(x, y).y;   // Light is about the square of the pixel's value.
                            a += share * s * s;
                            b += w * w;
                        }
                    if (bx == 0 || bx + 96 > shown.width) continue;
                    whole += a;
                    wholeTruth += b;
                    worst.part = std::max(worst.part, std::fabs(a - b) / b);
                }
            worst.whole = std::max(worst.whole, std::fabs(whole - wholeTruth) / wholeTruth);
        };
        Picture now = scene.Draw(1 + frame / kFps);
        for (int k = 0; k < 24; ++k) {
            const double at = 5 + k * kFps / kHz;
            while (frame + 1 <= at + 1e-9) { now = scene.Draw(1 + ++frame / kFps); advance.Frame(now); }
            const Picture truth = scene.Draw(1 + at / kFps);
            look(asIs, now, truth, 1);
            look(steady, advance.Show(static_cast<float>(at - frame)), truth, 1);
            look(strobed, now, truth, k % 2 ? 0 : 2);
        }
        const auto print = [](const char* name, const Light& l) { printf("  %-14s off the true light by at most %.2f%%, any part of the picture %.2f%%\n", name, 100 * l.whole, 100 * l.part); };
        print("as is", asIs);
        print("steady motion", steady);
        print("black frames", strobed);
        CHECK(steady.whole < 0.005);
        CHECK(steady.whole < 1.1 * asIs.whole);
        CHECK(steady.part < 0.5 * asIs.part);
    }
}

TEST(SteadyMotionLosesNoThinBars) {
    // Each bar's light, between two frames: one that drops out for one refresh is a flicker.
    // As it is, and with a small copy 4 times smaller, as at 4K: there the bars are half a pixel wide in it.
    struct Run { int width, height; double smallHeight, step; int bar = 2, spacing = 0; };
    for (const Run& run : {Run{320, 180, 540, 4}, Run{320, 180, 540, 6}, Run{640, 360, 90, 5}, Run{640, 360, 90, 10}, Run{640, 360, 90, 14},
                           Run{640, 360, 90, 12, 8, 80}}) {
        const double step = run.step;
        Bars scene{run.width, run.height, run.bar, run.spacing};
        Advance advance;
        advance.smallHeight = run.smallHeight;
        double x = 0, worst = 0;
        for (int frame = 0; frame < 16; ++frame) {
            advance.Frame(scene.Draw(x += step));
            if (frame < 4 || frame % 3) continue;
            for (float part : {0.3f, 0.6f}) {
                const Picture shown = advance.Show(part), truth = scene.Draw(x + static_cast<double>(part) * step);
                for (int band = 0; band < 3; ++band)
                    for (int bar = 1; bar < 7; ++bar) {   // Those at the sides come and go.
                        const int at = scene.BarAt(band, bar, x + static_cast<double>(part) * step);
                        double got = 0, want = 0;
                        for (int y = scene.BandTop(band) + scene.BandHeight() / 2; y < scene.BandTop(band) + scene.BandHeight() * 8 / 10; ++y)
                            for (int i = at - 6; i < at + 2 * run.bar + 6; ++i) {
                                const double s = shown.Clamped(i, y).y, t = truth.Clamped(i, y).y;
                                got += s * s;
                                want += t * t;
                            }
                        worst = std::max(worst, std::fabs(got / want - 1));
                    }
            }
        }
        printf("  bars %d wide, %.0f pixels a frame, small copy %.0f times smaller: a bar's light is off by at most %.1f%%\n", run.bar, step,
               static_cast<double>(advance.scale), 100 * worst);
        CHECK(worst < 0.2);
    }
}

TEST(SteadyMotionKeepsItsLightAfterAHitch) {
    // Then the frames compared are several of the game's apart, and bars that repeat fit many motions: the
    // picture came apart and its light jumped by up to 14% for a refresh or two.
    const Bars scene{192, 128, 6, 48};
    const auto light = [](const Picture& p) {
        double sum = 0;
        for (const float3& c : p.px) sum += std::pow(c.y, 2.2);
        return sum;
    };
    double worst = 0;
    for (int skipped = 1; skipped <= 8; ++skipped)
        for (int start = 0; start < 12; start += 3) {
            Advance advance;
            double x = start * 4;
            for (int f = 0; f < 8; ++f) advance.Frame(scene.Draw(x += 4));
            CHECK(advance.TornNow() < kTornMost);
            advance.Frame(scene.Draw(x += 4 + 4 * skipped), true);
            for (float part : {0.4f, 0.8f, 1.25f}) worst = std::max(worst, std::fabs(light(advance.Show(part)) / light(scene.Draw(x)) - 1));
            for (int f = 0; f < 3; ++f) advance.Frame(scene.Draw(x += 4));
            CHECK(advance.TornNow() < kTornMost);   // Three frames later it moves on again.
        }
    printf("  bars after a hitch of 1 to 8 frames: the picture's light is off by at most %.1f%%\n", 100 * worst);
    CHECK(worst < 0.08);
}

TEST(SteadyMotionKeepsUpWithPansOverPixelArt) {
    // 1.99 took up to 1 in 5 frames of such a pan for a torn picture and showed it as it was: a hitch each time.
    double least = 1e9;
    for (int fighters : {0, 4})
        for (const auto& [side, up] : {float2(6, 0), float2(0, 6)}) {
            const Brawler scene{fighters};
            Advance advance;
            const auto at = [&](double f) { return scene.Draw(static_cast<int>(f), 300 + static_cast<int>(std::floor(f * side)), static_cast<int>(std::floor(f * up))); };
            for (int f = 0; f < 16; ++f) {
                advance.Frame(at(f));
                if (f < 3) continue;
                const Picture truth = at(f + 0.5);
                least = std::min(least, Closeness(advance.Show(0.5f), truth, Whole(truth)) - Closeness(advance.Show(0), truth, Whole(truth)));
            }
        }
    printf("  pans over pixel art: at least %.1f dB closer to the true picture than without\n", least);
    CHECK(least > 1);
}

TEST(SteadyMotionFollowsACameraThatStartsToMove) {
    // Not every thing that starts to move is a step: from its second frame on, a camera's pan is moved on in full.
    for (const auto& [side, up] : {float2(12, 0), float2(0, 12)}) {
        const Brawler scene{4};
        Advance advance;
        const auto at = [&](double f) { const double moved = std::max(0.0, f - 5); return scene.Draw(static_cast<int>(f), 300 + static_cast<int>(std::floor(moved * side)), static_cast<int>(std::floor(moved * up))); };
        for (int f = 0; f < 12; ++f) {
            advance.Frame(at(f));
            if (f < 6) continue;
            const Picture truth = at(f + 0.5);
            const double gain = Closeness(advance.Show(0.5f), truth, Whole(truth)) - Closeness(advance.Show(0), truth, Whole(truth));
            printf("  frame %d of a pan: %.1f dB closer\n", f - 5, gain);
            CHECK(f < 7 || gain > 1);
        }
    }
}

TEST(SteadyMotionLeavesStepsWhereTheyAre) {
    // Pixel art stays where a step put it. 2.23 carried every step on and took it back with the next frame: a flash
    // around the highlight, and text and sprites that judder.
    const auto wrong = [](const PixelMenu& scene, int from, int frames) {
        Advance advance;
        advance.smallHeight = PixelMenu::kHigh;
        int most = 0;
        for (int f = from; f < from + frames; ++f) {
            const Picture now = scene.Draw(f);
            advance.Frame(now);
            if (f < from + 4) continue;
            for (float part : {0.4f, 0.8f}) most = std::max(most, WrongPixels(advance.Show(part), now, Whole(now)));
        }
        return most;
    };
    const int highlight = wrong({PixelMenu::Highlight}, 14, 10), fighter = wrong({PixelMenu::Fighter}, 2, 24);
    const int text = wrong({PixelMenu::Text, 0.5}, 0, 16), slow = wrong({PixelMenu::Text, 0.25}, 0, 16);
    printf("  a menu's highlight %d pixels off at most, a sprite's arm %d, scrolling text %d and %d\n", highlight, fighter, text, slow);
    CHECK(highlight < 150);
    CHECK(fighter < 50);
    CHECK(text < 500);   // Of 260,000, 20,000 of them letters.
    CHECK(slow < 500);
}

TEST(SteadyMotionKeepsScrollingTextInItsBox) {
    // Text that glides is moved on, but not over the rim of its box: the letters would come and go there.
    for (double speed : {0.25, 0.5}) {
        const PixelMenu scene{PixelMenu::Text, speed, true};
        Advance advance;
        advance.smallHeight = PixelMenu::kHigh;
        constexpr Box kAbove{PixelMenu::kText.left, PixelMenu::kText.top - 8, PixelMenu::kText.right, PixelMenu::kText.top};
        constexpr Box kBelow{PixelMenu::kText.left, PixelMenu::kText.bottom, PixelMenu::kText.right, PixelMenu::kText.bottom + 8};
        int most = 0;
        for (int f = 0; f < 50; ++f) {
            const Picture now = scene.Draw(f);
            advance.Frame(now);
            if (f < 36) continue;   // It takes about half a second to know the rim.
            const Picture shown = advance.Show(0.8f);
            most = std::max({most, WrongPixels(shown, now, kAbove), WrongPixels(shown, now, kBelow)});
            CHECK(!Same(shown, now, PixelMenu::kText));   // The text itself is moved on.
        }
        printf("  text at %.2f big pixels a frame: %d pixels of the rim off at most\n", speed, most);
        CHECK(most < 20);
    }
}

TEST(SteadyMotionKeepsUpWithCameraFlicks) {
    // The camera turns faster, or back, from one frame to the next: that must not pass for a torn picture.
    const struct { float before, after; } flicks[]{{200, 900}, {900, 200}, {-400, 400}, {600, -300}, {120, 240}, {300, 1500}, {1200, -1200}};
    double least = 1e9;
    float torn = 0;
    for (const auto& [before, after] : flicks) {
        Street scene;
        scene.speed = before;
        Advance advance;
        Play(advance, scene, 6);
        scene.speed = after;
        double t = (1 + 6 / kFps) * static_cast<double>(before / after);   // From the same place.
        for (int f = 0; f < 3; ++f) {
            advance.Frame(scene.Draw(t += 1 / kFps));
            torn = std::max(torn, advance.TornNow());
            const Picture truth = scene.Draw(t + 0.5 / kFps);
            least = std::min(least, Closeness(advance.Show(0.5f), truth, Whole(truth)) - Closeness(advance.Show(0), truth, Whole(truth)));
        }
    }
    printf("  camera flicks: at least %.1f dB closer to the true picture than without, torn at most %.3f\n", least, torn);
    CHECK(least > 5);
    CHECK(torn < kTornMost);
}

TEST(SteadyMotionIsEvenAtAnyFrameRate) {
    struct { const char* name; std::vector<GameFrame> game; double least; } games[]{
        {"60 fps", Limited(60, 0.3), 10}, {"60 fps, uneven hand-over", Limited(60, 1.5), 7}, {"30 fps", Limited(30, 0.5), 20},
        {"100 fps", Limited(100, 0.3), 10}, {"50 to 110 fps", Free(50, 110, 0.03), 6}, {"50 to 110 fps, uneven", Free(50, 110, 0.10), 2},
        {"130 to 200 fps", Free(130, 200, 0.05), 3}};
    for (double hz : {120.0, 144.0, 240.0})
        for (const auto& g : games) {
            const Timing t = Simulate(g.game, hz);
            printf("  %3.0f Hz, %-26s off its place %.2f -> %.2f ms, behind %.1f -> %.1f ms\n", hz, g.name, t.asIs, t.steady, t.behindAsIs, t.behindSteady);
            CHECK(t.steady * g.least < t.asIs);
            CHECK(t.behindSteady < t.behindAsIs);
            CHECK(t.back < 0.02);
        }
}

TEST(SteadyMotionSeesRepeatedFrames) {
    // 30 pictures a second, each presented twice.
    AdvanceClock clock;
    clock.Reset(1000);
    int taken = 0;
    double now = 0;
    for (int f = 0; f < 20; ++f) {
        now = clock.Stamp(f * 1000.0 / 60);
        if (clock.Take(now, f % 2 == 1)) ++taken;
        else CHECK(f % 2 == 1);
    }
    CHECK(taken <= 11);
    CHECK(std::fabs(clock.interval - 1000.0 / 30) < 0.5);
    // It stands still: soon every repeat is the picture to show.
    int waited = 0;
    while (waited < 10 && !clock.Take(clock.Stamp(now + ++waited * 1000.0 / 60), true)) {}
    CHECK(waited <= 3);
}

TEST(SteadyMotionTellsAHitchByTheClock) {
    // Any even pace is none, at any frame rate and with uneven hand-overs; a late frame is one, and the two after it.
    for (double fps : {30.0, 60.0, 100.0, 144.0}) {
        refsim::Rng rng(3);
        AdvanceClock clock;
        clock.Reset(1000);
        double t = 1000;
        const auto next = [&](double frames) { clock.Take(clock.Stamp((t += frames * 1000 / fps) + 0.15 * rng.Uniform() * 1000 / fps), false); return clock.AfterHitch(); };
        for (int f = 0; f < 10; ++f) next(1);
        int hitches = 0;
        for (int f = 0; f < 500; ++f) hitches += next(1);
        CHECK_EQ(hitches, 0);
        CHECK(next(2.2));
        CHECK(next(1) && next(1));
        for (int f = 0; f < 3; ++f) next(1);
        CHECK(!next(1));
        // The game stands still for a while, then moves again and hitches.
        for (int f = 0; f < 24; ++f) clock.Take(clock.Stamp(t += 1000 / fps), true);
        for (int f = 0; f < 4; ++f) next(1);
        CHECK(!clock.AfterHitch());
        CHECK(next(2.2));
    }
}

TEST(SteadyMotionEndsInAHitch) {
    AdvanceClock clock;
    clock.Reset(1000);
    for (int f = 0; f < 30; ++f) {
        clock.Take(clock.Stamp(f * 1000.0 / 60), false);
        clock.For(f * 1000.0 / 60 + 8, 1000.0 / 120);
    }
    const double last = 29 * 1000.0 / 60 + 8;
    double advance = 0;
    for (int k = 1; k < 30; ++k) {
        const double next = clock.For(last + k * 1000.0 / 120, 1000.0 / 120);
        CHECK(next >= advance);
        advance = next;
    }
    CHECK(std::fabs(advance - AdvanceClock::kMost) < 1e-9);
    clock.Take(clock.Stamp(last + 400), false);
    CHECK(clock.For(last + 410, 1000.0 / 120) == 0);
}

// 1.97: black frames and CRT beam no longer need the game at a share of the refresh rate. (Behind
// core::StrobeGuard, like all strobing.)
TEST(StrobingKeepsItsOwnTimeAtAnyFrameRate) {
    constexpr double kHz = 144, kRefresh = 1000 / kHz;
    for (double ratio : {2.0, 3.0})
        for (const auto& game : {Limited(60, 1.5), Limited(30, 0.5), Free(50, 110, 0.10), Free(130, 200, 0.05)}) {
            DisplayPacedMotion motion;
            motion.Reset(ratio, 1000, false);
            size_t next = 0;
            int refreshes = 0, cycles = 0;
            for (double t = 100; t < game.back().ready - 200; t += kRefresh) {
                for (; next < game.size() && game[next].handed <= t; ++next)
                    CHECK(motion.Publish(motion.AcquireWriteSlot(next), next + 1, game[next].handed) <= game[next].handed);   // The game is never held.
                const auto plan = motion.BeginRefresh(t, kRefresh, 0, next);
                if (!plan.show) continue;
                // Lit, dark (, dark), lit ... whatever the game does.
                CHECK(plan.newCycle == (refreshes % static_cast<int>(ratio) == 0));
                CHECK(plan.windowStart == refreshes % static_cast<int>(ratio));
                CHECK(!plan.hold);
                cycles += plan.newCycle;
                ++refreshes;
            }
            CHECK(cycles > 200);
        }
}

TEST(StrobedPicturesAreMovedOnToo) {
    for (float speed : kSpeeds) {
        // A 60 fps game lit 72 times a second (every second refresh of 144 Hz), as an eye that follows
        // the movement sees it: against a game that really draws 72.
        constexpr double kStrobe = 72;
        Street scene;
        scene.speed = speed;
        const Box ground{40, 222, 380, 266};
        Advance advance;
        Play(advance, scene, 6);
        Picture now = scene.Draw(1 + 6 / kFps);
        std::vector<Picture> asIs, moved, real;
        int frame = 6;
        for (int k = 0; k < 6; ++k) {
            const double at = 6 + k * kFps / kStrobe;
            while (frame + 1 <= at + 1e-9) { now = scene.Draw(1 + ++frame / kFps); advance.Frame(now); }
            asIs.push_back(now);
            moved.push_back(advance.Show(static_cast<float>(at - frame)));
            real.push_back(scene.Draw(1 + at / kFps));
        }
        const Picture seenReal = Seen(real, -scene.speed, kStrobe, 0.5);
        const double plain = Closeness(Seen(asIs, -scene.speed, kStrobe, 0.5), seenReal, ground);
        const double ours = Closeness(Seen(moved, -scene.speed, kStrobe, 0.5), seenReal, ground);
        printf("  %.0f pixels a second, against a real 72 fps: as is %.1f dB, moved on %.1f dB\n", static_cast<double>(speed), plain, ours);
        CHECK(ours > plain + 10);
    }
}

TEST(EveryFlashOfAStrobingDisplayShowsAPictureOfItsOwn) {
    // 1.99, core/display_strobe.h. A backlight that flashes for a tenth of each refresh at 120 Hz and a 60 fps game,
    // as an eye that follows the movement sees it, against a game that really draws 120.
    for (float speed : kSpeeds) {
        constexpr double kFlash = 120;
        Street scene;
        scene.speed = speed;
        const Box ground{40, 222, 380, 266};
        Advance advance;
        Play(advance, scene, 6);
        Picture now = scene.Draw(1 + 6 / kFps);
        std::vector<Picture> asIs, moved, real;
        int frame = 6;
        for (int k = 0; k < 8; ++k) {
            const double at = 6 + k * kFps / kFlash;
            while (frame + 1 <= at + 1e-9) { now = scene.Draw(1 + ++frame / kFps); advance.Frame(now); }
            asIs.push_back(now);   // Each picture is flashed twice: double edges.
            moved.push_back(advance.Show(static_cast<float>(at - frame)));
            real.push_back(scene.Draw(1 + at / kFps));
        }
        const Picture seenReal = Seen(real, -scene.speed, kFlash, 0.1);
        const double plain = Closeness(Seen(asIs, -scene.speed, kFlash, 0.1), seenReal, ground);
        const double ours = Closeness(Seen(moved, -scene.speed, kFlash, 0.1), seenReal, ground);
        printf("  %.0f pixels a second, against a real 120 fps on a strobing display: as is %.1f dB, moved on %.1f dB\n", static_cast<double>(speed), plain, ours);
        CHECK(ours > plain + 10);
    }
}
