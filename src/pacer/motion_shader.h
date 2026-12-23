// FlatlinePacer.dll: the motion clarity shader (HLSL, compiled in the game with
// d3dcompiler_47.dll, which every Windows 10 and 11 has).
//
// The beam formula is Blur Busters' CRT beam simulator, rewritten for Flatline's
// subframe schedule (core/motion.h):
//
//   Blur Busters CRT Beam Simulator BFI
//   Copyright 2024 Mark Rejhon (@BlurBusters) & Timothy Lottes (@NOTimothyLottes)
//   MIT License. https://github.com/blurbusters/crt-beam-simulator
//   Full license text: third_party/crt-beam-simulator/LICENSE.txt (ships with Flatline).
//
// The sharper rolling scan (1.52) uses the anti scan-and-hold row timing from
// Timothy Lottes' rolling black frame shaders (RBF, BF2):
//
//   Copyright 2024 Timothy Lottes (@NOTimothyLottes) & Mark Rejhon (@BlurBusters)
//   MIT License. Full text: third_party/lottes-rbf/LICENSE.txt (ships with Flatline).
//
// Each pixel row is lit by the "beam" at tube * ratio refreshes into its game
// frame and gives off its light (gain x ratio x the pixel's linear brightness,
// in refreshes of full brightness) from then on; a refresh shows the part of
// that light that falls inside it. Frames c, c-1 and c-2 are read so a bright
// pixel's phosphor tail carries into the next frame's refreshes. With tube = 0
// for every row (no scan) and gain 1/ratio this is plain black frame insertion.
//
// Decoding to linear light and back is what keeps the scan free of bands: SDR
// uses a pure power law (gamma 2.2 by default, as Windows and most TVs in PC
// mode are set); HDR games are decoded from scRGB or PQ and measured against the
// display's peak brightness, which leaves headroom to brighten the lit refresh.
#pragma once

namespace flatline::motion {

constexpr const char kMotionShader[] = R"HLSL(
cbuffer Params : register(b0) {
    float ratio;        // Refreshes per game frame.
    float windowStart;  // This refresh's start, in refreshes from frame c's start.
    float gain;         // Brightness: light per frame = gain x ratio x pixel.
    float gamma;        // SDR display gamma.
    float encoding;     // 0 SDR gamma, 1 scRGB (linear, 1 = 80 nits), 2 HDR10 PQ.
    float peakScale;    // HDR: input units -> fraction of the display's peak.
    float splitX;       // Pixels at x < splitX show the game unchanged (same average brightness).
    float scan;         // core::MotionShaderScan: + 1 rolling scan top to bottom (else the whole screen at once), + 2 colors kept together (1.49), + 4 sharper rolling scan (1.52).
    float srgbView;     // 1: the render target encodes sRGB itself (output linear).
    float boost;        // Pulsar-style: extra brightness for the current frame.
    float hold;         // Pulsar-style, SDR: share of the frame's light on the held refresh.
    float ceiling;      // 1.33 bright-scene guard: most light per refresh (fraction of peak; 0 = 1).
    float phase;        // 1.34 LCD image-retention guard: light starts this many refreshes later.
    float hdrFix;       // 1.42 fixes for HDR games (core/hdr_fix.h): 1 on.
    float fixBlack;     // 1: gamma 2.2 shadows below fixWhite.
    float fixWhite;     // Black floor reference white, fraction of the display's peak.
    float fixGain;      // Brightness.
    float fixTarget;    // Highlights fitted under this (fraction of peak); 0: no fitting.
    float peakNits;     // The display's peak in nits (the fit works in PQ).
    float gradeOnly;    // 1: no motion clarity, only the HDR fixes on the game's frame.
    float fixSourcePq;  // 1.50: PQ of the game's peak after brightness (the fit's source).
    float fixMaxLum;    // The display target's PQ as a fraction of fixSourcePq.
    float fixKnee;      // BT.2390's knee, same scale.
    float soft;         // 1.89: share of the steady picture mixed in (core::StrobeEase; 0: full strobing).
};

Texture2D<float4> frame0 : register(t0);   // Game frame c.
Texture2D<float4> frame1 : register(t1);   // c - 1.
Texture2D<float4> frame2 : register(t2);   // c - 2.

float4 VS(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

// 1.42: ST 2084 for one value in nits (the highlight fit works in PQ).
float PqFromNits(float nits) {
    float y = pow(saturate(nits / 10000.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
float NitsFromPq(float e) {
    float p = pow(saturate(e), 1.0 / 78.84375);
    return 10000.0 * pow(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125);
}

// ITU-R BT.2390 EETF from the game's own peak (1.50: fixSourcePq, worked out on
// the CPU with the target and the knee) onto the display's target `target` nits.
float Eetf(float nits, float target) {
    float e1 = PqFromNits(nits) / fixSourcePq;
    if (e1 >= 1.0) return target;
    float ks = fixKnee;
    if (e1 <= ks) return nits;
    float t = (e1 - ks) / (1.0 - ks);
    float t2 = t * t;
    float t3 = t2 * t;
    float e2 = (2 * t3 - 3 * t2 + 1) * ks + (t3 - 2 * t2 + t) * (1 - ks) + (-2 * t3 + 3 * t2) * fixMaxLum;
    return min(NitsFromPq(e2 * fixSourcePq), target);
}

// 1.50: the brightest channel in BT.2020, where the display clips (scRGB is BT.709).
float MaxChannel2020(float3 c) {
    if (encoding < 1.5) c = float3(dot(c, float3(0.627404, 0.329283, 0.043313)), dot(c, float3(0.069097, 0.919540, 0.011362)), dot(c, float3(0.016391, 0.088013, 0.895595)));
    return max(c.r, max(c.g, c.b));
}

// 1.42 fixes for HDR games, on light as a fraction of the display's peak.
float3 Grade(float3 n) {
    if (hdrFix < 0.5) return n;
    // 1.50: only light in the SDR range is re-shaped; negative scRGB channels
    // (colors outside BT.709) keep their value and are scaled with the rest.
    if (fixBlack > 0.5) {
        float3 v = max(n, 0) / fixWhite;
        float3 srgb = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
        float3 deeper = fixWhite * pow(saturate(srgb), 2.2);
        n = (v < 1.0 && n > 0) ? deeper : n;
    }
    n *= fixGain;
    if (fixTarget > 0) {
        float m = MaxChannel2020(n) * peakNits;
        if (m > 0) n *= Eetf(m, fixTarget * peakNits) / m;
    }
    return n;
}

float3 Decode(float3 v) {
    if (encoding < 0.5) return pow(saturate(v), gamma);
    if (encoding < 1.5) return Grade((gradeOnly > 0.5 ? v : clamp(v, 0, 65504.0)) * peakScale);   // 1.49: no infinities (FP16).
    float3 p = pow(saturate(v), 1.0 / 78.84375);
    float3 l = pow(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125);
    return Grade(l * peakScale);
}

// ... also with the colors outside sRGB, which scRGB writes as values below zero (1.97).
float3 DecodeAll(float3 v) {
    return encoding > 0.5 && encoding < 1.5 ? Grade(clamp(v, -65504.0, 65504.0) * peakScale) : Decode(v);
}

float3 Encode(float3 n) {
    if (encoding < 0.5) return srgbView > 0.5 ? saturate(n) : pow(saturate(n), 1.0 / gamma);
    if (encoding < 1.5) return n / peakScale;
    float3 l = saturate(n / peakScale);
    float3 p = pow(l, 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * p) / (1 + 18.6875 * p), 78.84375);
}

float3 Overlap(float3 start, float3 end, float a, float b) {
    return max(0, min(end, b) - max(start, a));
}

// One frame's light in this refresh, from `start` on, at most `cap` per refresh.
// Keep colors (1.49, core::BeamLightRgb): every channel follows the brightest
// channel's timing at its own share, so no refresh is grayer than the pixel.
float3 Spread(float3 L, float start, float a, float b, float cap, bool keep) {
    if (!keep) return cap * Overlap(start.xxx, start + L / cap, a, b);
    float m = max(L.r, max(L.g, L.b));
    float lit = max(0, min(start + m / cap, b) - max(start, a));   // 0 when m is 0: no branch.
    return L * (cap * lit / max(m, 1e-30));
}

// 1.52 sharper rolling scan (Lottes' anti scan-and-hold, MIT, see above): a
// row's start moves quickly past the middle of a refresh, so most rows light
// in one refresh instead of being split over two (which holds them twice as
// long). q^8 / (q^8 + (1 - q)^8) of the start's fraction q, so whole numbers stay.
float Sharpen(float s, bool sharp) {
    float q = frac(s);
    float q2 = q * q, r = 1.0 - q, r2 = r * r;
    float q8 = q2 * q2 * q2 * q2, r8 = r2 * r2 * r2 * r2;
    return sharp ? floor(s) + q8 / (q8 + r8) : s;
}

float4 PS(float4 pos : SV_Position) : SV_Target {
    int3 xy = int3(int2(pos.xy), 0);
    float4 c0 = frame0.Load(xy);
    if (gradeOnly > 0.5) {
        // 1.42: only the HDR fixes; the left half unchanged when comparing.
        if (pos.x < splitX) return c0;
        return float4(Encode(Decode(c0.rgb)), c0.a);
    }
    float k = ratio * gain;
    if (pos.x < splitX) {
        // Comparison half: the game as it is, at the same average brightness.
        return float4(Encode(DecodeAll(c0.rgb) * gain), 1);
    }
    float width, height;
    frame0.GetDimensions(width, height);
    bool rolling = fmod(scan, 2.0) > 0.5;
    bool keep = fmod(scan, 4.0) > 1.5;
    bool sharp = scan > 3.5;
    float s = rolling ? (pos.y / height) * ratio : 0.0;
    float a = windowStart;
    float b = windowStart + 1.0;
    float o = frac(a);   // 1.52: the refresh grid's offset from this frame's start (fractional ratios).
    float3 L0 = Decode(c0.rgb) * boost * k;
    float3 L1 = Decode(frame1.Load(xy).rgb) * k;
    float3 L2 = Decode(frame2.Load(xy).rgb) * k;
    // A ceiling below the peak (bright HDR scenes, see core::AblTargetCeiling)
    // spreads each pixel's light over more refreshes at a lower level.
    float cap = ceiling > 0.0 ? ceiling : 1.0;
    // The LCD guard's shift is added after the sharpening, so it still slides smoothly.
    float3 light = Spread(L0, Sharpen(s - o, sharp) + o + phase, a, b, cap, keep)
                 + Spread(L1, Sharpen(s - ratio - o, sharp) + o + phase, a, b, cap, keep)
                 + Spread(L2, Sharpen(s - 2.0 * ratio - o, sharp) + o + phase, a, b, cap, keep);
    if (hold > 0 && windowStart > 0.5) light = max(light, Decode(c0.rgb) * hold);
    light = lerp(light, Decode(c0.rgb) * gain, soft);
    return float4(Encode(light), 1);
}

// Bright-scene guard (1.33): a histogram of frame c's light in the lit refresh,
// one pixel per bin of a 16 x 1 target (core::kAblBins, core::AblBinUpper):
// (samples, summed luminance in refreshes of the display's peak) over a 64 x 36 grid.
float2 MS(float4 pos : SV_Position) : SV_Target {
    int bin = int(pos.x);
    float width, height;
    frame0.GetDimensions(width, height);
    float k = ratio * gain * boost;
    float3 w = encoding > 1.5 ? float3(0.2627, 0.6780, 0.0593) : float3(0.2126, 0.7152, 0.0722);
    float count = 0;
    float sum = 0;
    [loop] for (int y = 0; y < 36; ++y) {
        [loop] for (int x = 0; x < 64; ++x) {
            int2 p = int2((x + 0.5) * width / 64.0, (y + 0.5) * height / 36.0);
            float lum = dot(Decode(frame0.Load(int3(p, 0)).rgb), w) * k;
            int b = lum > 0 ? clamp(int(floor(2.0 * log2(lum) + 14.0)) + 1, 0, 15) : 0;
            if (b == bin) { count += 1.0; sum += lum; }
        }
    }
    return float2(count, sum);
}

// 1.85: Flatline's overlay inside the picture (core/osd_share.h), drawn over it
// with premultiplied blending (ONE, INV_SRC_ALPHA). The overlay is premultiplied
// sRGB; SDR white in HDR is Windows' SDR content brightness (osdWhite, a fraction
// of the display's peak), as Windows itself shows SDR windows there.
cbuffer Osd : register(b1) {
    float2 osdOrigin;   // The overlay's top left in the picture, pixels.
    float osdWhite;
    float osdReserved;
};
Texture2D<float4> osd : register(t3);

float LinearFromSrgb(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }

float4 OsdPS(float4 pos : SV_Position) : SV_Target {
    float4 c = osd.Load(int3(int2(pos.xy - osdOrigin), 0));
    if (c.a <= 0) return float4(0, 0, 0, 0);
    float3 s = saturate(c.rgb / c.a);
    if (encoding < 0.5 && srgbView < 0.5) return c;   // SDR as the overlay window shows it.
    float3 l = float3(LinearFromSrgb(s.r), LinearFromSrgb(s.g), LinearFromSrgb(s.b));
    if (encoding < 0.5) return float4(l * c.a, c.a);
    if (encoding > 1.5) l = float3(dot(l, float3(0.627404, 0.329283, 0.043313)), dot(l, float3(0.069097, 0.919540, 0.011362)), dot(l, float3(0.016391, 0.088013, 0.895595)));
    return float4(Encode(l * osdWhite) * c.a, c.a);
}
)HLSL";

} // namespace flatline::motion
