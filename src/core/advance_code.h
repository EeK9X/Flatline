// Flatline core: steady motion's picture math (1.97), one source for the graphics
// card and for the tests.
//
// Everything inside FL_CODE(...) is written in the part of HLSL that is also valid
// C++. FlatlinePacer.dll takes it as text and compiles it for the graphics card
// (pacer/steady_shader.h); the tests take it as C++ (tests/advance_cpu.h), so
// what the simulation measures is the code that runs in a game.
//
// The job: the game hands over frame n (now) and n - 1 (before). For a refresh
// that shows the screen `advance` frame intervals after frame n, draw where
// everything will be by then. No later frame is waited for, so nothing is added
// to the lag. Steps, in the order they run:
//
//   MatchCell    per new frame, coarse to fine: how far each 4 x 4 cell of a small
//                gray copy of the picture moved since the frame before.
//   RefineCell   makes that exact on the full picture, where the small copy is smaller.
//   SettleCell   replaces vectors that matched nothing (a part of the picture that
//                was hidden before) by their neighbors', and averages equal ones.
//   TornShare    per new frame: how much of the picture still comes apart.
//   StillPixel   per new frame: pixels that stay put while the picture around them
//                moves (score, map, crosshair, subtitles). They are never moved.
//   LandCell     per refresh: which motions arrive at each cell by then (up to
//                three; more than one where objects cover each other).
//   ShowPixel    per refresh: takes the pixel from where it is in frame n, by the
//                motion that really carries it.
//
// Units: "cells" are 4 x 4 pixels of the small copy; motion is in pixels of the
// small copy per game frame; the small copy is `scale` times smaller than the game's
// picture. The names a side has to provide (textures, sizes) are listed at each block.
//
// Split in blocks: MSVC's limit for one string literal is 16 KB.
#pragma once

#ifndef FL_CODE
#define FL_CODE(name, ...) constexpr const char name[] = #__VA_ARGS__;
#endif

// Needs: GrayNow(level, int2), GrayBefore(level, float2) (x the gray, y how much of it is not Still), ParentFlow(int2), PastFlow(float2).
FL_CODE(kAdvanceMatchCode,

float GrayDiff(int2 corner, float2 back, int level) {
    float sum = 0.0f;
    float weight = 0.5f;
    FL_LOOP for (int y = 0; y < 8; ++y) {
        FL_LOOP for (int x = 0; x < 8; ++x) {
            int2 p = corner + int2(x, y);
            float2 a = GrayNow(level, p);
            float2 b = GrayBefore(level, float2(float(p.x), float(p.y)) - back);
            float w = a.y * b.y;
            sum += abs(a.x - b.x) * w;
            weight += w;
        }
    }
    return sum / weight;
}

struct Match { float2 v; float cost; float raw; };

// Of motions that fit the same, the shortest: a pattern that repeats fits many.
float Far(float2 v) { return min((abs(v.x) + abs(v.y)) * 0.0004f, 0.015f); }

// `pull`: how strongly it holds on to `guess` where the picture doesn't say.
Match TryMotion(Match best, float2 v, float2 guess, float pull, int2 corner, float unit, int level) {
    if (v.x == best.v.x && v.y == best.v.y && best.cost < 1e8f) return best;
    float raw = GrayDiff(corner, v / unit, level);
    float2 off = abs(v - guess) / unit;
    float cost = raw + pull * min(off.x + off.y, 12.0f) + Far(v);
    if (cost < best.cost) { best.v = v; best.cost = cost; best.raw = raw; }
    return best;
}

// What moved this way a frame ago still does, unless something else fits better.
Match Keep(Match best, float2 past, int2 corner, float unit, int level) {
    float raw = GrayDiff(corner, past / unit, level);
    float cost = raw - (level == 0 ? 0.004f : 0.010f) + Far(past);
    if (cost < best.cost) { best.v = past; best.cost = cost; best.raw = raw; }
    return best;
}

float4 MatchCell(int2 cell, int level, int coarsest) {
    float unit = float(1 << level);
    int2 corner = cell * 4 - int2(2, 2);
    Match best;
    best.v = float2(0.0f, 0.0f); best.cost = 1e9f; best.raw = 1e9f;
    float2 guess = float2(0.0f, 0.0f);
    float pull = level == coarsest ? 0.0045f : 0.0006f;   // At first: the shortest way that fits.
    float2 past = PastFlow((float2(float(cell.x), float(cell.y)) + 0.5f) * unit);
    if (level == coarsest) {
        FL_LOOP for (int y = -5; y <= 5; ++y) {
            FL_LOOP for (int x = -7; x <= 7; ++x) {
                best = TryMotion(best, float2(float(x), float(y)) * unit, guess, pull, corner, unit, level);
            }
        }
    } else {
        int2 parent = int2(cell.x >> 1, cell.y >> 1);
        int2 side = int2((cell.x & 1) * 2 - 1, (cell.y & 1) * 2 - 1);
        guess = ParentFlow(parent);
        best = TryMotion(best, guess, guess, pull, corner, unit, level);
        best = TryMotion(best, ParentFlow(parent + int2(side.x, 0)), guess, pull, corner, unit, level);
        best = TryMotion(best, ParentFlow(parent + int2(0, side.y)), guess, pull, corner, unit, level);
        best = TryMotion(best, ParentFlow(parent + side), guess, pull, corner, unit, level);
        best = TryMotion(best, ParentFlow(parent - int2(side.x, 0)), guess, pull, corner, unit, level);
        best = TryMotion(best, ParentFlow(parent - int2(0, side.y)), guess, pull, corner, unit, level);
        best = TryMotion(best, float2(0.0f, 0.0f), guess, pull, corner, unit, level);
    }
    best = Keep(best, past, corner, unit, level);
    int rounds = level == 0 ? 5 : 2;
    float stride = unit;
    float2 last = float2(0.0f, 0.0f);
    FL_LOOP for (int r = 0; r < rounds; ++r) {
        if (r >= 2) stride *= 0.5f;
        float2 c = best.v;
        if (r == 1 && c.x == last.x && c.y == last.y) continue;
        last = c;
        FL_LOOP for (int i = 0; i < 9; ++i) {
            if (i % 2 == 1) best = TryMotion(best, c + float2(float(i % 3 - 1), float(i / 3 - 1)) * stride, guess, pull, corner, unit, level);
        }
    }
    float lo = 1.0f;
    float hi = 0.0f;
    FL_LOOP for (int t = 0; t < 16; ++t) {
        float g = GrayNow(level, corner + int2((t & 3) * 2, (t >> 2) * 2) + int2(1, 1)).x;
        lo = min(lo, g);
        hi = max(hi, g);
    }
    return float4(best.v.x, best.v.y, best.raw, hi - lo);
}
)

// Needs: RawFlow(int2) (MatchCell's result, finest level), PastFlow(float2), Now(float2), Before(float2),
// WasStill(int2), scale.
// Thin lines are blurred in the small copy: a cell's motion is made exact on the full picture.
FL_CODE(kAdvanceRefineCode,

float FullDiff(float2 middle, float2 move) {
    float sum = 0.0f;
    float weight = 0.5f;
    FL_LOOP for (int i = 0; i < 64; ++i) {
        float row = float(i / 8);
        float2 at = middle + (float2(float(i % 8) + frac(row * 0.618f), row + 0.5f) - 4.0f) * scale;
        float3 d = abs(Now(at) - Before(at - move));
        float w = WasStill(int2(floor(at))) > 0.7f ? 0.0f : 1.0f;
        sum += (d.x + d.y + d.z) * w / 3.0f;
        weight += w;
    }
    return sum / weight;
}

struct Exact { float2 move; float cost; float raw; };

Exact TryExact(Exact best, float2 move, float extra, float2 middle) {
    if (move.x == best.move.x && move.y == best.move.y && best.cost < 1e8f) return best;
    float raw = FullDiff(middle, move);
    float cost = raw + extra + min((abs(move.x) + abs(move.y)) / scale * 0.0004f, 0.015f);   // As Far.
    if (cost < best.cost) { best.move = move; best.cost = cost; best.raw = raw; }
    return best;
}

float4 RefineCell(int2 cell) {
    float4 own = RawFlow(cell);
    float2 middle = (float2(float(cell.x), float(cell.y)) + 0.5f) * 4.0f * scale;
    Exact best;
    best.move = float2(own.x, own.y) * scale; best.cost = 1e9f; best.raw = 1e9f;
    best = TryExact(best, best.move, 0.0f, middle);
    FL_LOOP for (int i = 0; i < 9; ++i) {
        float4 side = RawFlow(cell + int2(i % 3 - 1, i / 3 - 1) * 2);
        if (i % 2 == 1) best = TryExact(best, float2(side.x, side.y) * scale, 0.001f, middle);
    }
    best = TryExact(best, PastFlow(float2(float(cell.x), float(cell.y)) + 0.5f) * scale, -0.002f, middle);
    float stride = 0.5f * scale;
    FL_LOOP for (int r = 0; r < 4; ++r) {
        float2 c = best.move;
        FL_LOOP for (int k = 0; k < 9; ++k) {
            if (k % 2 == 1) best = TryExact(best, c + float2(float(k % 3 - 1), float(k / 3 - 1)) * stride, 0.0003f, middle);
        }
        stride *= 0.5f;
    }
    return float4(best.move.x / scale, best.move.y / scale, min(own.z, best.raw), own.w);
}
)

// Needs: RawFlow(int2) (RefineCell's result), PastCell(int2) (SettleCell's result for frame n - 1), CellsWide,
// CellsHigh, Follow() (FollowShare's result).
// A cell is trusted when its match is good for how much detail it has.
FL_CODE(kAdvanceSettleCode,

float MatchTrust(float4 f) { return saturate(1.5f - 25.0f * f.z / (0.06f + f.w)); }

// 1: this frame continues the one before. 0: it doesn't (a cut, a flash over the whole
// screen), so nothing moves and the frame is shown as it is.
float FollowShare() {
    float lost = 0.0f;
    FL_LOOP for (int i = 0; i < 24 * 14; ++i) {
        int2 cell = int2((2 * (i % 24) + 1) * CellsWide / 48, (2 * (i / 24) + 1) * CellsHigh / 28);
        if (MatchTrust(RawFlow(cell)) < 0.2f) lost += 1.0f;
    }
    return saturate(3.0f - 6.0f * lost / 336.0f);
}

// How much of a motion to carry on past frame n, 0 to 1. Pixel art takes steps: a sprite's arm moves up by one big
// pixel and stays there, text scrolls by one every other frame. Carried on, it is past its place until the next
// frame puts it back, and that is a judder. So: nothing of what stood still a frame ago, a little more with each
// frame it goes on, and of 2 pixels, then 1, then 2 only the 1. A motion that just changes a lot (the camera turns) counts
// at once. So does the second frame of a fast one (a hundredth of the picture's height a frame, more than any big pixel): a
// camera that starts to move.
float CarryFrom(float speed, float4 past) {
    float was = length(float2(past.x, past.y));
    if (was < 0.15f * speed) return past.z > 1.5f ? 1.0f : 0.0f;
    if (was < 0.45f * speed || min(was, speed) > 0.04f * float(CellsHigh)) return 1.0f;
    return min((min(past.z, 1.0f) * was + 0.15f * speed) / speed, 1.0f);
}

// By what was there in the frame before, and right around it: the edge of a thing moves into cells that were
// plain background. Where something that stands still just uncovered a part of what moves, all of that was something
// else: what was at this cell itself is asked as well. Stored beside the motion; 2: nothing is known (a cut).
float CarryShare(int2 cell, float2 v) {
    if (Follow() < 0.01f) return 2.0f;
    float speed = length(v);
    if (speed < 0.02f) return 0.0f;
    int2 from = int2(floor(float2(float(cell.x), float(cell.y)) + 0.5f - v * 0.25f));
    float carry = CarryFrom(speed, PastCell(cell));
    FL_LOOP for (int i = 0; i < 9; ++i) carry = max(carry, CarryFrom(speed, PastCell(from + int2(i % 3 - 1, i / 3 - 1))));
    return carry;
}

float4 SettleCell(int2 cell) {
    float4 own = RawFlow(cell);
    float bestSum = 1e9f;
    float2 middle = float2(own.x, own.y);
    FL_LOOP for (int i = 0; i < 9; ++i) {
        float4 a = RawFlow(cell + int2(i % 3 - 1, i / 3 - 1));
        float sum = 0.0f;
        FL_LOOP for (int j = 0; j < 25; ++j) {
            float4 b = RawFlow(cell + int2(j % 5 - 2, j / 5 - 2));
            float gap = j == 6 || j == 7 || j == 8 || (j >= 11 && j <= 13) || (j >= 16 && j <= 18) ? 1.0f : 0.15f;
            sum += gap * (0.05f + MatchTrust(b)) * min(abs(a.x - b.x) + abs(a.y - b.y), 6.0f);
        }
        sum += 1.5f * (1.0f - MatchTrust(a));
        if (sum < bestSum) { bestSum = sum; middle = float2(a.x, a.y); }
    }
    float ownTrust = MatchTrust(own);
    float2 off = abs(float2(own.x, own.y) - middle);
    if (ownTrust > 0.8f && own.w > 0.08f && off.x + off.y < 40.0f) {
        float mates = 0.0f;
        FL_LOOP for (int k = 0; k < 9; ++k) {
            float4 b = RawFlow(cell + int2(k % 3 - 1, k / 3 - 1));
            if (k != 4 && abs(b.x - own.x) + abs(b.y - own.y) < 1.0f) mates += 1.0f;
        }
        if (mates > 1.5f) middle = float2(own.x, own.y);
    }
    float2 sumV = float2(0.0f, 0.0f);
    float weight = 0.0f;
    FL_LOOP for (int m = 0; m < 25; ++m) {
        float4 b = RawFlow(cell + int2(m % 5 - 2, m / 5 - 2));
        if (abs(b.x - middle.x) + abs(b.y - middle.y) < 0.6f) {
            float w = 0.01f + MatchTrust(b) * b.w;
            sumV += float2(b.x, b.y) * w;
            weight += w;
        }
    }
    float2 v = (weight > 0.0f ? sumV / weight : middle) * Follow();
    return float4(v.x, v.y, CarryShare(cell, v), own.w);
}
)

// Needs: Flow(int2) (SettleCell's result), CellsWide, CellsHigh.
// The share of the picture where cells side by side move apart. Edges of things that move make up a few
// percent of a picture. After a hitch the frames compared are far apart, and a pattern that
// repeats fits many motions: its cells each pick another one. Above kTornMost (core/steady_motion.h)
// the frame is shown as it is. Its motion is kept, as the start for the next one.
FL_CODE(kAdvanceTornCode,

float TornShare() {
    float torn = 0.0f;
    FL_LOOP for (int i = 0; i < 24 * 14; ++i) {
        int2 cell = int2((2 * (i % 24) + 1) * CellsWide / 48, (2 * (i / 24) + 1) * CellsHigh / 28);
        float4 f = Flow(cell);
        float mates = 0.0f;
        FL_LOOP for (int k = 0; k < 9; ++k) {
            float4 b = Flow(cell + int2(k % 3 - 1, k / 3 - 1));
            if (abs(b.x - f.x) + abs(b.y - f.y) < 1.0f + 0.04f * (abs(f.x) + abs(f.y))) mates += 1.0f;
        }
        if (mates < 5.5f) torn += 1.0f;   // Itself among them.
    }
    return torn / 336.0f;
}
)

// Needs: Flow(int2) (SettleCell's result), CellsWide, CellsHigh.
// Up to three motions that arrive at a cell, the nearest first. Returned one at a
// time (`rank` 0..2): xy the motion, z how far from the cell it lands (cells), w how much of it to carry on (CarryShare).
FL_CODE(kAdvanceLandCode,

struct Landing { float4 a; float4 b; float4 c; };

bool SameMotion(float2 a, float2 b) {
    float2 d = abs(a - b);
    return d.x + d.y < 0.75f + 0.04f * (abs(a.x) + abs(a.y));
}

Landing LandCell(int2 cell, float advance) {
    Landing out3;
    out3.a = float4(0.0f, 0.0f, 99.0f, 0.0f);
    out3.b = out3.a;
    out3.c = out3.a;
    FL_LOOP for (int y = -10; y <= 10; ++y) {
        FL_LOOP for (int x = -14; x <= 14; ++x) {
            float4 f = Flow(cell + int2(x, y));
            float2 v = float2(f.x, f.y);
            float carry = min(f.z, 1.0f);
            float2 d = abs(float2(float(x), float(y)) + v * (advance * carry * 0.25f));
            float gap = max(d.x, d.y);
            if (gap < 2.5f) {
                float4 e = float4(v.x, v.y, gap, carry);
                if (SameMotion(v, float2(out3.a.x, out3.a.y)) || out3.a.z > 90.0f) {
                    if (gap < out3.a.z) out3.a = e;
                } else if (SameMotion(v, float2(out3.b.x, out3.b.y)) || out3.b.z > 90.0f) {
                    if (gap < out3.b.z) out3.b = e;
                } else if (gap < out3.c.z) {
                    out3.c = e;
                }
            }
        }
    }
    if (out3.b.z < out3.a.z) { float4 t = out3.a; out3.a = out3.b; out3.b = t; }
    if (out3.a.z > 90.0f) { float4 own = Flow(cell); out3.a = float4(own.x, own.y, 1.0f, min(own.z, 1.0f)); }
    return out3;
}
)

// Needs: Flow1..3(int2 cell) (LandCell's three results), Now(float2), Before(float2)
// (the game's frames, full size, 0..1 as the eye sees them), Texel(int2, before) (a pixel of frame n
// or n - 1 as the game encoded it), Still(int2) (StillPixel's result), scale, Curve (the power that
// turns the game's encoding into light: 1, 2 or 6).
FL_CODE(kAdvanceShowCode,

// Mixing pixels has to be done in light: mixed as encoded, a thin bright line gets darker between
// two pixels than on one, and shimmers as it moves.
float3 ToLight(float3 c) {
    if (Curve < 1.5f) return c;
    float3 square = c * c;
    return Curve < 4.0f ? square : square * square * square;
}

float3 FromLight(float3 c) {
    if (Curve < 1.5f) return c;
    return Curve < 4.0f ? sqrt(c) : pow(c, float3(1.0f, 1.0f, 1.0f) / 6.0f);
}

// Between pixels: Catmull-Rom, which keeps detail, held within the four pixels around so that
// it never rings. On a pixel's center: that pixel.
float4 FineWeights(float t) {
    return float4(t * (-0.5f + t * (1.0f - 0.5f * t)), 1.0f + t * t * (-2.5f + 1.5f * t),
                  t * (0.5f + t * (2.0f - 1.5f * t)), t * t * (-0.5f + 0.5f * t));
}

float3 Fine(float2 at, bool before) {
    float2 corner = floor(at - 0.5f);
    float2 t = at - 0.5f - corner;
    int2 p = int2(corner);
    float4 wx = FineWeights(t.x);
    float4 wy = FineWeights(t.y);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float3 lo = float3(1e9f, 1e9f, 1e9f);
    float3 hi = float3(-1e9f, -1e9f, -1e9f);
    FL_LOOP for (int j = 0; j < 4; ++j) {
        float3 a = ToLight(Texel(p + int2(-1, j - 1), before));
        float3 b = ToLight(Texel(p + int2(0, j - 1), before));
        float3 c = ToLight(Texel(p + int2(1, j - 1), before));
        float3 d = ToLight(Texel(p + int2(2, j - 1), before));
        sum += (a * wx.x + b * wx.y + c * wx.z + d * wx.w) * wy[j];
        if (j == 1 || j == 2) {
            lo = min(lo, min(b, c));
            hi = max(hi, max(b, c));
        }
    }
    return FromLight(min(max(sum, lo), hi));
}

float Differs(float3 a, float3 b) {
    float3 d = abs(a - b);
    return max(d.x, max(d.y, d.z));
}

// How badly the picture around `at` (frame n) fits frame n - 1 moved by `v`: a small cross.
float Misfit(float2 at, float2 v) {
    float2 dx = float2(max(1.0f, scale * 1.5f), 0.0f);
    float2 dy = float2(0.0f, dx.x);
    float sum = 2.0f * Differs(Now(at), Before(at - v));
    sum += Differs(Now(at + dx), Before(at + dx - v)) + Differs(Now(at - dx), Before(at - dx - v));
    sum += Differs(Now(at + dy), Before(at + dy - v)) + Differs(Now(at - dy), Before(at - dy - v));
    return sum / 6.0f;
}

// Which of the motions that arrive at `at` carries the pixel shown there, and (z) how much of it to carry on.
float3 PickMotion(float2 at, float advance, int2 cell) {
    float4 a = Flow1(cell);
    float4 b = Flow2(cell);
    float4 c = Flow3(cell);
    float2 va = float2(a.x, a.y);
    float3 outA = float3(a.x, a.y, a.w);
    float3 outB = float3(b.x, b.y, b.w);
    if (b.z > 90.0f) return outA;
    float2 vb = float2(b.x, b.y);
    float2 xa = at - va * (advance * a.w * scale);
    float2 xb = at - vb * (advance * b.w * scale);
    float aa = Misfit(xa, va * scale);
    float ab = Misfit(xa, vb * scale);
    float ba = Misfit(xb, va * scale);
    float bb = Misfit(xb, vb * scale);
    if (c.z < 90.0f) {
        float2 vc = float2(c.x, c.y);
        float2 xc = at - vc * (advance * c.w * scale);
        float cc = Misfit(xc, vc * scale);
        if (cc + 0.004f < min(aa, bb) && cc < Misfit(xc, va * scale) && cc < Misfit(xc, vb * scale)) return float3(c.x, c.y, c.w);
    }
    bool isA = aa <= ab + 0.002f && aa < 0.2f;
    bool isB = bb <= ba + 0.002f && bb < 0.2f;
    if (isA && !isB) return outA;
    if (isB && !isA) return outB;
    // Both arrive, or neither does: the one with detail to go by. A plain part fits any motion.
    return ab - aa >= ba - bb ? outA : outB;
}

float3 ShowPixel(int2 pixel, float advance) {
    float2 at = float2(float(pixel.x), float(pixel.y)) + 0.5f;
    if (Still(pixel) > 0.7f) return Texel(pixel, false);
    float2 grid = at / (4.0f * scale) - 0.5f;
    int2 g0 = int2(floor(grid));
    float2 t = grid - float2(float(g0.x), float(g0.y));
    float4 f00 = Flow1(g0);
    float4 f10 = Flow1(g0 + int2(1, 0));
    float4 f01 = Flow1(g0 + int2(0, 1));
    float4 f11 = Flow1(g0 + int2(1, 1));
    float2 v00 = float2(f00.x, f00.y);
    bool one = Flow2(g0).z > 90.0f && Flow2(g0 + int2(1, 0)).z > 90.0f && Flow2(g0 + int2(0, 1)).z > 90.0f && Flow2(g0 + int2(1, 1)).z > 90.0f;
    float2 lo = min(min(v00, float2(f10.x, f10.y)), min(float2(f01.x, f01.y), float2(f11.x, f11.y)));
    float2 hi = max(max(v00, float2(f10.x, f10.y)), max(float2(f01.x, f01.y), float2(f11.x, f11.y)));
    float2 spread = hi - lo;
    float2 v = lerp(lerp(v00, float2(f10.x, f10.y), t.x), lerp(float2(f01.x, f01.y), float2(f11.x, f11.y), t.x), t.y);
    float carry = lerp(lerp(f00.w, f10.w, t.x), lerp(f01.w, f11.w, t.x), t.y);
    bool plain = one && spread.x + spread.y < 1.0f + 0.04f * (abs(v.x) + abs(v.y));
    if (!plain) {
        float3 picked = PickMotion(at, advance, int2(floor(at / (4.0f * scale))));
        v = float2(picked.x, picked.y);
        carry = picked.z;
    }
    float2 move = v * scale;
    float2 from = at - move * (advance * carry);
    float3 color = Fine(from, false);
    // A pixel that stays put covers this one in frame n: the frame before shows it.
    if (Still(int2(floor(from))) > 0.7f) {
        float2 older = from - move;
        color = Still(int2(floor(older))) > 0.7f ? Texel(pixel, false) : Fine(older, true);
    }
    return color;
}
)

// Needs: Now, Before, WasStill(int2) (this pass's result for frame n - 1, 0..1), Flow(int2), scale.
FL_CODE(kAdvanceStillCode,

// How badly the picture around `at` fits having moved by `v`: its worst point.
float WorstMisfit(float2 at, float2 v) {
    float worst = 0.0f;
    FL_LOOP for (int i = 0; i < 9; ++i) {
        float2 o = float2(float(i % 3 - 1), float(i / 3 - 1)) * (i % 2 == 1 ? 1.0f : 2.0f * scale);
        float3 d = abs(Now(at + o) - Before(at + o - v));
        worst = max(worst, max(d.x, max(d.y, d.z)));
    }
    return worst;
}

float StillPixel(int2 pixel) {
    float2 at = float2(float(pixel.x), float(pixel.y)) + 0.5f;
    float3 change = abs(Now(at) - Before(at));
    if (max(change.x, max(change.y, change.z)) > 0.006f) return 0.0f;
    float was = WasStill(pixel);
    // The picture moves here, and no motion around explains what this pixel shows: it stays put.
    int2 cell = int2(floor(at / (4.0f * scale)));
    float moving = 0.0f;
    float misfit = 1.0f;
    FL_LOOP for (int k = 0; k < 9; k += 2) {
        float4 f = Flow(cell + int2((k % 3 - 1) * 2, (k / 3 - 1) * 2));
        float speed = abs(f.x) + abs(f.y);
        if (speed > 0.1f && misfit > 0.06f) {
            moving = max(moving, speed);
            misfit = min(misfit, WorstMisfit(at, float2(f.x, f.y) * scale));
        }
    }
    // Sure once enough of the moving picture went past (12 pixels of the small copy): a plain
    // part of it looks the same for a while too.
    if (moving > 0.1f && misfit > 0.06f) return min(was + clamp(moving, 0.5f, 2.0f) * 0.125f, 1.0f);
    return was > 0.5f ? was : max(was - 0.02f, 0.0f);
}
)
