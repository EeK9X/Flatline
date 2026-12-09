#version 450
// Flatline motion clarity (Vulkan): the same math as motion_shader.h (HLSL),
// including Blur Busters' CRT beam simulator formula:
//   Blur Busters CRT Beam Simulator BFI
//   Copyright 2024 Mark Rejhon (@BlurBusters) & Timothy Lottes (@NOTimothyLottes)
//   MIT License. https://github.com/blurbusters/crt-beam-simulator
// Rebuild motion_spirv.h with tools/build-shaders.sh after changing this file.

layout(push_constant) uniform Params {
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
    float reserved0;
} p;

layout(set = 0, binding = 0) uniform sampler2D frame0;   // Game frame c.
layout(set = 0, binding = 1) uniform sampler2D frame1;   // c - 1.
layout(set = 0, binding = 2) uniform sampler2D frame2;   // c - 2.

layout(location = 0) out vec4 outColor;

// 1.42: ST 2084 for one value in nits (the highlight fit works in PQ).
float PqFromNits(float nits) {
    float y = pow(clamp(nits / 10000.0, 0.0, 1.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}
float NitsFromPq(float e) {
    float q = pow(clamp(e, 0.0, 1.0), 1.0 / 78.84375);
    return 10000.0 * pow(max(q - 0.8359375, 0.0) / (18.8515625 - 18.6875 * q), 1.0 / 0.1593017578125);
}

// ITU-R BT.2390 EETF from the game's own peak (1.50: fixSourcePq, worked out on
// the CPU with the target and the knee) onto the display's target `target` nits.
float Eetf(float nits, float target) {
    float e1 = PqFromNits(nits) / p.fixSourcePq;
    if (e1 >= 1.0) return target;
    float ks = p.fixKnee;
    if (e1 <= ks) return nits;
    float t = (e1 - ks) / (1.0 - ks);
    float t2 = t * t;
    float t3 = t2 * t;
    float e2 = (2.0 * t3 - 3.0 * t2 + 1.0) * ks + (t3 - 2.0 * t2 + t) * (1.0 - ks) + (-2.0 * t3 + 3.0 * t2) * p.fixMaxLum;
    return min(NitsFromPq(e2 * p.fixSourcePq), target);
}

// 1.50: the brightest channel in BT.2020, where the display clips (scRGB is BT.709).
float MaxChannel2020(vec3 c) {
    if (p.encoding < 1.5) c = vec3(dot(c, vec3(0.627404, 0.329283, 0.043313)), dot(c, vec3(0.069097, 0.919540, 0.011362)), dot(c, vec3(0.016391, 0.088013, 0.895595)));
    return max(c.r, max(c.g, c.b));
}

// 1.42 fixes for HDR games, on light as a fraction of the display's peak.
vec3 Grade(vec3 n) {
    if (p.hdrFix < 0.5) return n;
    // 1.50: only light in the SDR range is re-shaped; negative scRGB channels
    // (colors outside BT.709) keep their value and are scaled with the rest.
    if (p.fixBlack > 0.5) {
        vec3 v = max(n, vec3(0.0)) / p.fixWhite;
        vec3 srgb = mix(1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, v * 12.92, lessThanEqual(v, vec3(0.0031308)));
        vec3 deeper = p.fixWhite * pow(clamp(srgb, 0.0, 1.0), vec3(2.2));
        n = mix(n, deeper, bvec3(vec3(lessThan(v, vec3(1.0))) * vec3(greaterThan(n, vec3(0.0)))));
    }
    n *= p.fixGain;
    if (p.fixTarget > 0.0) {
        float m = MaxChannel2020(n) * p.peakNits;
        if (m > 0.0) n *= Eetf(m, p.fixTarget * p.peakNits) / m;
    }
    return n;
}

vec3 Decode(vec3 v) {
    if (p.encoding < 0.5) return pow(clamp(v, 0.0, 1.0), vec3(p.gamma));
    if (p.encoding < 1.5) return Grade((p.gradeOnly > 0.5 ? v : clamp(v, vec3(0.0), vec3(65504.0))) * p.peakScale);   // 1.49: no infinities (FP16).
    vec3 q = pow(clamp(v, 0.0, 1.0), vec3(1.0 / 78.84375));
    vec3 l = pow(max(q - 0.8359375, vec3(0.0)) / (18.8515625 - 18.6875 * q), vec3(1.0 / 0.1593017578125));
    return Grade(l * p.peakScale);
}

vec3 Encode(vec3 n) {
    if (p.encoding < 0.5) return p.srgbView > 0.5 ? clamp(n, 0.0, 1.0) : pow(clamp(n, 0.0, 1.0), vec3(1.0 / p.gamma));
    if (p.encoding < 1.5) return n / p.peakScale;
    vec3 l = clamp(n / p.peakScale, 0.0, 1.0);
    vec3 q = pow(l, vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * q) / (1.0 + 18.6875 * q), vec3(78.84375));
}

vec3 Overlap(vec3 start, vec3 end, float a, float b) {
    return max(vec3(0.0), min(end, vec3(b)) - max(start, vec3(a)));
}

// One frame's light in this refresh, from `start` on, at most `cap` per refresh.
// Keep colors (1.49, core::BeamLightRgb): every channel follows the brightest
// channel's timing at its own share, so no refresh is grayer than the pixel.
// 1.52 sharper rolling scan: Timothy Lottes' anti scan-and-hold row timing
// (RBF/BF2, (c) 2024 Timothy Lottes & Mark Rejhon, MIT, third_party/lottes-rbf).
float Sharpen(float s, bool sharp) {
    float q = fract(s);
    float q2 = q * q, r = 1.0 - q, r2 = r * r;
    float q8 = q2 * q2 * q2 * q2, r8 = r2 * r2 * r2 * r2;
    return sharp ? floor(s) + q8 / (q8 + r8) : s;
}

vec3 Spread(vec3 L, float start, float a, float b, float cap, bool keep) {
    if (!keep) return cap * Overlap(vec3(start), vec3(start) + L / cap, a, b);
    float m = max(L.r, max(L.g, L.b));
    float lit = max(0.0, min(start + m / cap, b) - max(start, a));   // 0 when m is 0: no branch.
    return L * (cap * lit / max(m, 1e-30));
}

void main() {
    ivec2 xy = ivec2(gl_FragCoord.xy);
    vec4 c0 = texelFetch(frame0, xy, 0);
    if (p.gradeOnly > 0.5) {
        // 1.42: only the HDR fixes; the left half unchanged when comparing.
        outColor = gl_FragCoord.x < p.splitX ? c0 : vec4(Encode(Decode(c0.rgb)), c0.a);
        return;
    }
    float k = p.ratio * p.gain;
    if (gl_FragCoord.x < p.splitX) {
        // Comparison half: the game as it is, at the same average brightness.
        outColor = vec4(Encode(Decode(c0.rgb) * p.gain), 1.0);
        return;
    }
    float height = float(textureSize(frame0, 0).y);
    bool rolling = mod(p.scan, 2.0) > 0.5;
    bool keep = mod(p.scan, 4.0) > 1.5;
    bool sharp = p.scan > 3.5;
    float s = rolling ? (gl_FragCoord.y / height) * p.ratio : 0.0;
    float a = p.windowStart;
    float b = p.windowStart + 1.0;
    float o = fract(a);   // 1.52: the refresh grid's offset from this frame's start (fractional ratios).
    vec3 L0 = Decode(c0.rgb) * p.boost * k;
    vec3 L1 = Decode(texelFetch(frame1, xy, 0).rgb) * k;
    vec3 L2 = Decode(texelFetch(frame2, xy, 0).rgb) * k;
    // A ceiling below the peak (bright HDR scenes) spreads each pixel's light
    // over more refreshes at a lower level.
    float cap = p.ceiling > 0.0 ? p.ceiling : 1.0;
    // The LCD guard's shift is added after the sharpening, so it still slides smoothly.
    vec3 light = Spread(L0, Sharpen(s - o, sharp) + o + p.phase, a, b, cap, keep)
               + Spread(L1, Sharpen(s - p.ratio - o, sharp) + o + p.phase, a, b, cap, keep)
               + Spread(L2, Sharpen(s - 2.0 * p.ratio - o, sharp) + o + p.phase, a, b, cap, keep);
    if (p.hold > 0.0 && p.windowStart > 0.5) light = max(light, Decode(c0.rgb) * p.hold);
    outColor = vec4(Encode(light), 1.0);
}
