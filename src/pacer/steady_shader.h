// FlatlinePacer.dll: steady motion's shader (1.97, HLSL, compiled at run time as
// motion_shader.h's is). The math is core/advance_code.h, the same source the tests
// run on the processor; this file gives it its textures and runs it pass by pass.
//
//   GrayCS, HalfCS   the new frame's small gray copy and its halves (mips 1..4)
//   MatchCS          once per mip, coarse to fine: how far each cell moved
//   RefineCS         makes that exact on the full picture
//   ChangedCS, GatherCS, FollowCS   does the frame continue the one before, and is it the same one again?
//   SettleCS         the motion that is used
//   TornCS           how much of the picture it tears apart
//   StillCS          pixels that stay put (score, map, crosshair)
//   LandCS           per refresh: which motions arrive at each cell
//   ShowPS           per refresh: the picture
#pragma once

#include "core/advance_code.h"

namespace flatline::motion {

// Matches the shader's cbuffer Steady.
struct SteadyConstants {
    int32_t size[2]{};       // The game's picture.
    int32_t gray[2]{};       // The small copy, mip 0.
    int32_t cells[2]{};      // Its cells.
    int32_t level = 0;       // The mip a pass works on.
    int32_t coarsest = 0;
    float advance = 0;       // How far on, in game frames.
    float scale = 1;         // The game's picture is this many times larger than the small copy.
    float linearScale = 0;   // scRGB: 1 / the brightest value to tell apart; 0: the picture is encoded for the eye already.
    float split = -1;        // Left of this pixel column the game's own frame shows (split screen).
    float curve = 2;         // The power that turns the picture's values into light, near enough for mixing pixels.
    float unused[3]{};
};

constexpr const char kSteadyShaderHead[] = R"hlsl(
#define FL_LOOP [loop]
cbuffer Steady : register(b0) {
    int2 Size;
    int2 GraySize;
    int2 Cells;
    int Level;
    int Coarsest;
    float Advance;
    float scale;
    float LinearScale;
    float Split;
    float Curve;
    float3 Unused;
};
Texture2D<float4> NowTexture : register(t0);
Texture2D<float4> BeforeTexture : register(t1);
Texture2D<float2> GrayNowTexture : register(t3);
Texture2D<float2> GrayBeforeTexture : register(t4);
Texture2D<float4> RawTexture : register(t5);
Texture2D<float4> FlowTexture : register(t6);
Texture2D<float4> PastFlowTexture : register(t7);
Texture2D<float> StillTexture : register(t8);
Texture2D<float> WasStillTexture : register(t9);
Texture2D<float2> FollowTexture : register(t10);
Texture2D<float4> Land1 : register(t11);
Texture2D<float4> Land2 : register(t12);
Texture2D<float4> Land3 : register(t13);
Texture2D<float> Blocks : register(t14);
SamplerState Smooth : register(s0);

int2 Within(int2 p, int2 size) { return clamp(p, int2(0, 0), size - 1); }
int2 GrayAt(int level) { return max(GraySize >> level, int2(1, 1)); }
// 0..1, even steps to the eye.
float3 Seen(float3 c) { return LinearScale > 0.0f ? sqrt(saturate(c * LinearScale)) : saturate(c); }
float3 Now(float2 at) { return Seen(NowTexture.SampleLevel(Smooth, at / float2(Size), 0).rgb); }
float3 Before(float2 at) { return Seen(BeforeTexture.SampleLevel(Smooth, at / float2(Size), 0).rgb); }
float3 Texel(int2 p, bool before) {
    int3 at = int3(Within(p, Size), 0);
    return before ? BeforeTexture.Load(at).rgb : NowTexture.Load(at).rgb;
}
float2 GrayNow(int level, int2 p) { return GrayNowTexture.Load(int3(Within(p, GrayAt(level)), level)); }
float2 GrayBefore(int level, float2 p) { return GrayBeforeTexture.SampleLevel(Smooth, (p + 0.5f) / float2(GrayAt(level)), level); }
float2 ParentFlow(int2 c) { return RawTexture.Load(int3(Within(c, (GrayAt(Level + 1) + 3) / 4), 0)).xy; }
float2 PastFlow(float2 c) { return PastFlowTexture.Load(int3(Within(int2(c), Cells), 0)).xy; }
float4 PastCell(int2 c) { return PastFlowTexture.Load(int3(Within(c, Cells), 0)); }
float4 RawFlow(int2 c) { return RawTexture.Load(int3(Within(c, Cells), 0)); }
float4 Flow(int2 c) { return FlowTexture.Load(int3(Within(c, Cells), 0)); }
float4 Flow1(int2 c) { return Land1.Load(int3(Within(c, Cells), 0)); }
float4 Flow2(int2 c) { return Land2.Load(int3(Within(c, Cells), 0)); }
float4 Flow3(int2 c) { return Land3.Load(int3(Within(c, Cells), 0)); }
float Still(int2 p) { return StillTexture.Load(int3(Within(p, Size), 0)); }
float WasStill(int2 p) { return WasStillTexture.Load(int3(Within(p, Size), 0)); }
float Follow() { return FollowTexture.Load(int3(0, 0, 0)).x; }
#define CellsWide Cells.x
#define CellsHigh Cells.y
)hlsl";

// Each entry point is compiled with the block of math it needs only.
constexpr const char kSteadyTornCode[] = R"hlsl(
RWTexture2D<float2> TornOut : register(u0);
[numthreads(1, 1, 1)]
void TornCS(uint3 id : SV_DispatchThreadID) {
    TornOut[int2(0, 0)] = float2(TornShare(), 0.0f);
}
)hlsl";

constexpr const char kSteadyGrayCode[] = R"hlsl(
RWTexture2D<float2> GrayOut : register(u0);
[numthreads(8, 8, 1)]
void GrayCS(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (p.x >= GraySize.x || p.y >= GraySize.y) return;
    int s = int(scale);
    float sum = 0.0f;
    float moves = 0.0f;
    [loop] for (int i = 0; i < s * s; ++i) {
        int2 at = p * s + int2(i % s, i / s);
        sum += dot(Seen(Texel(at, false)), float3(0.299f, 0.587f, 0.114f));
        moves += WasStill(at) > 0.7f ? 0.0f : 1.0f;
    }
    GrayOut[p] = float2(sum, moves) / float(s * s);
}
)hlsl";

constexpr const char kSteadyHalfCode[] = R"hlsl(
Texture2D<float2> Finer : register(t15);
RWTexture2D<float2> GrayOut : register(u0);
[numthreads(8, 8, 1)]
void HalfCS(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    int2 size = GrayAt(Level);
    int2 fine = GrayAt(Level - 1);
    if (p.x >= size.x || p.y >= size.y) return;
    GrayOut[p] = 0.25f * (Finer.Load(int3(Within(p * 2, fine), 0)) + Finer.Load(int3(Within(p * 2 + int2(1, 0), fine), 0)) +
                          Finer.Load(int3(Within(p * 2 + int2(0, 1), fine), 0)) + Finer.Load(int3(Within(p * 2 + 1, fine), 0)));
}
)hlsl";

constexpr const char kSteadyMatchCode[] = R"hlsl(
RWTexture2D<float4> RawOut : register(u0);
[numthreads(8, 8, 1)]
void MatchCS(uint3 id : SV_DispatchThreadID) {
    int2 size = (GrayAt(Level) + 3) / 4;
    if (int(id.x) >= size.x || int(id.y) >= size.y) return;
    RawOut[id.xy] = MatchCell(int2(id.xy), Level, Coarsest);
}
)hlsl";

// Is the new frame the one before again? Each block of 8 x 8 says if any of it changed, and
// each 8 x 8 of those again; FollowCS looks at the few that are left.
constexpr const char kSteadyChangedCode[] = R"hlsl(
RWTexture2D<float> ChangedOut : register(u0);
[numthreads(8, 8, 1)]
void ChangedCS(uint3 id : SV_DispatchThreadID) {
    float changed = 0.0f;
    [loop] for (int i = 0; i < 64; ++i) {
        int3 p = int3(Within(int2(id.xy) * 8 + int2(i & 7, i >> 3), GraySize), 0);
        changed += abs(GrayNowTexture.Load(p).x - GrayBeforeTexture.Load(p).x);
    }
    ChangedOut[id.xy] = changed > 0.0f ? 1.0f : 0.0f;
}
)hlsl";

constexpr const char kSteadyGatherCode[] = R"hlsl(
RWTexture2D<float> ChangedOut : register(u0);
[numthreads(8, 8, 1)]
void GatherCS(uint3 id : SV_DispatchThreadID) {
    float changed = 0.0f;
    [loop] for (int i = 0; i < 64; ++i) changed = max(changed, Blocks.Load(int3(int2(id.xy) * 8 + int2(i & 7, i >> 3), 0)));
    ChangedOut[id.xy] = changed;
}
)hlsl";

constexpr const char kSteadyFollowCode[] = R"hlsl(
RWTexture2D<float2> FollowOut : register(u0);
[numthreads(1, 1, 1)]
void FollowCS(uint3 id : SV_DispatchThreadID) {
    int2 blocks = (GraySize + 63) / 64;
    float changed = 0.0f;
    [loop] for (int i = 0; i < blocks.x * blocks.y; ++i) changed = max(changed, Blocks.Load(int3(i % blocks.x, i / blocks.x, 0)));
    FollowOut[int2(0, 0)] = float2(FollowShare(), changed);
}
)hlsl";

constexpr const char kSteadyRefineCode[] = R"hlsl(
RWTexture2D<float4> ExactOut : register(u0);
[numthreads(8, 8, 1)]
void RefineCS(uint3 id : SV_DispatchThreadID) {
    if (int(id.x) >= Cells.x || int(id.y) >= Cells.y) return;
    ExactOut[id.xy] = RefineCell(int2(id.xy));
}
)hlsl";

constexpr const char kSteadySettleCode[] = R"hlsl(
RWTexture2D<float4> FlowOut : register(u0);
[numthreads(8, 8, 1)]
void SettleCS(uint3 id : SV_DispatchThreadID) {
    if (int(id.x) >= Cells.x || int(id.y) >= Cells.y) return;
    FlowOut[id.xy] = SettleCell(int2(id.xy));
}
)hlsl";

constexpr const char kSteadyStillCode[] = R"hlsl(
RWTexture2D<float> StillOut : register(u0);
[numthreads(8, 8, 1)]
void StillCS(uint3 id : SV_DispatchThreadID) {
    if (int(id.x) >= Size.x || int(id.y) >= Size.y) return;
    StillOut[id.xy] = StillPixel(int2(id.xy));
}
)hlsl";

constexpr const char kSteadyLandCode[] = R"hlsl(
RWTexture2D<float4> LandOut1 : register(u0);
RWTexture2D<float4> LandOut2 : register(u1);
RWTexture2D<float4> LandOut3 : register(u2);
[numthreads(8, 8, 1)]
void LandCS(uint3 id : SV_DispatchThreadID) {
    if (int(id.x) >= Cells.x || int(id.y) >= Cells.y) return;
    Landing l = LandCell(int2(id.xy), Advance);
    LandOut1[id.xy] = l.a;
    LandOut2[id.xy] = l.b;
    LandOut3[id.xy] = l.c;
}
)hlsl";

constexpr const char kSteadyShowCode[] = R"hlsl(
float4 ShowVS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0f : -1.0f, id == 2 ? -3.0f : 1.0f, 0.0f, 1.0f); }
float4 ShowPS(float4 position : SV_Position) : SV_Target {
    int2 pixel = int2(position.xy);
    return float4(position.x < Split ? Texel(pixel, false) : ShowPixel(pixel, Advance), 1.0f);
}
)hlsl";

} // namespace flatline::motion
