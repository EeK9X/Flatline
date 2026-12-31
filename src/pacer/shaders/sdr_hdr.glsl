// Flatline SDR to HDR (Vulkan): the same picture as kShader in sdr_hdr.cpp makes in Direct3D (core/sdr_hdr.h).
// SCENE: the bright-scene amount of this frame, into a 1 x 1 image. Else: the frame, into the scRGB swap chain image.
layout(push_constant) uniform Params {
    float paper, peak, budget, srgb, width, height, first, colors, vivid;
    float encoded;   // Tests only: the swap chain is SDR, so the linear picture is encoded for it.
} p;
layout(set = 0, binding = 0) uniform sampler2D game;
layout(set = 1, binding = 0) uniform sampler2D amountTex;
layout(location = 0) out vec4 result;

vec3 Decode(vec3 v) {
    v = clamp(v, 0.0, 1.0);
    if (p.srgb > 0.5) return mix(pow((v + 0.055) / 1.055, vec3(2.4)), v / 12.92, lessThanEqual(v, vec3(0.04045)));
    return pow(v, vec3(2.2));
}
float Luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float Bright(vec3 c) {
    float y = Luma(c);
    if (p.colors < 0.5) return y;
    float m = max(c.r, max(c.g, c.b));
    return m + (y - m) * (2.0 / 3.0);
}
// PumboAutoHDR's shoulder (Filippo Tarpini, MIT): t^2.5 above the knee.
float Extra(float y) {
    if (p.peak <= p.paper || y <= 0.5) return 0.0;
    float t = (min(y, 1.0) - 0.5) / 0.5;
    return (p.peak - p.paper) * t * t * sqrt(t);
}

#ifdef SCENE
void main() {
    float target = 1.0;
    if (p.budget > 0.0) {
        float base = 0.0, extra = 0.0;
        for (int gy = 0; gy < 18; ++gy) {
            for (int gx = 0; gx < 32; ++gx) {
                vec3 c = Decode(texelFetch(game, ivec2((float(gx) + 0.5) * p.width / 32.0, (float(gy) + 0.5) * p.height / 18.0), 0).rgb);
                base += Luma(c) * p.paper;
                float y = Bright(c);
                extra += y > 1e-6 ? Extra(y) * Luma(c) / y : 0.0;
            }
        }
        base /= 576.0;
        extra /= 576.0;
        target = extra > 0.0 ? clamp((p.budget - base) / extra, 0.0, 1.0) : 1.0;
    }
    float previous = p.first > 0.5 ? target : texelFetch(amountTex, ivec2(0), 0).r;
    result = vec4(previous + (target - previous) * (target < previous ? 0.25 : 0.05));
}
#else
vec3 Vivid(vec3 c) {
    if (p.vivid <= 1.001) return c;
    // Written row by row, so a vector goes on the left.
    const mat3 to2020 = mat3(0.627404, 0.329283, 0.043313, 0.069097, 0.919540, 0.011362, 0.016391, 0.088013, 0.895595);
    const mat3 from2020 = mat3(1.660491, -0.587641, -0.072850, -0.124550, 1.132900, -0.008349, -0.018151, -0.100579, 1.118730);
    float y = Luma(c);
    float top = max(max(p.peak, p.paper), max(c.r, max(c.g, c.b)));
    vec3 wide = max((vec3(y) + (c - vec3(y)) * p.vivid) * to2020, vec3(0.0));
    float most = max(wide.r, max(wide.g, wide.b));
    if (most > top) wide *= top / most;
    return wide * from2020;
}
void main() {
    vec3 c = Decode(texelFetch(game, ivec2(gl_FragCoord.xy), 0).rgb);
    float y = Bright(c);
    float outY = y * p.paper + texelFetch(amountTex, ivec2(0), 0).r * Extra(y);
    vec3 o = Vivid(y > 1e-6 ? c * (outY / y) : c * p.paper);
    if (p.encoded > 0.5) { o = clamp(o, 0.0, 1.0); o = mix(1.055 * pow(o, vec3(1.0 / 2.4)) - 0.055, o * 12.92, lessThanEqual(o, vec3(0.0031308))); }
    result = vec4(o, 1.0);
}
#endif
