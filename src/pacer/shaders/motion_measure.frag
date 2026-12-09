#version 450
// Flatline motion clarity (Vulkan): the bright-scene guard's measurement (1.34),
// the same as MS in motion_shader.h (HLSL). Parameters and Decode as in motion.frag,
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
    float scan;         // 1: rolling scan top to bottom; 0: whole screen at once (black frames).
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

layout(location = 0) out vec2 outBin;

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
    if (p.encoding < 1.5) return Grade((p.gradeOnly > 0.5 ? v : max(v, vec3(0.0))) * p.peakScale);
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

// One pixel per bin of a 16 x 1 target (core::kAblBins, core::AblBinUpper):
// (samples, summed luminance in refreshes of the display's peak) over a 64 x 36 grid.
void main() {
    int bin = int(gl_FragCoord.x);
    vec2 size = vec2(textureSize(frame0, 0));
    float k = p.ratio * p.gain * p.boost;
    vec3 w = p.encoding > 1.5 ? vec3(0.2627, 0.6780, 0.0593) : vec3(0.2126, 0.7152, 0.0722);
    float count = 0.0;
    float sum = 0.0;
    for (int y = 0; y < 36; ++y) {
        for (int x = 0; x < 64; ++x) {
            ivec2 q = ivec2((float(x) + 0.5) * size.x / 64.0, (float(y) + 0.5) * size.y / 36.0);
            float lum = dot(Decode(texelFetch(frame0, q, 0).rgb), w) * k;
            int b = lum > 0.0 ? clamp(int(floor(2.0 * log2(lum) + 14.0)) + 1, 0, 15) : 0;
            if (b == bin) { count += 1.0; sum += lum; }
        }
    }
    outBin = vec2(count, sum);
}
