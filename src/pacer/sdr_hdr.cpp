#include "pacer/sdr_hdr.h"
#include "pacer/sdr_hdr_shared.h"

#include <d3d10_1.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <intrin.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <string>

#include "core/hdr.h"
#include "core/sdr_hdr.h"
#include "pacer/color_space.h"
#include "pacer/d3d_device.h"
#include "pacer/motion_loop.h"

namespace flatline::sdrhdr {
namespace {

namespace core = spikebuster::core;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

core::PacerBlock* g_block = nullptr;
bool g_factoryHooked = false;
bool g_d3d12Hooked = false, g_d3d12Tried = false;
bool g_d3d11Hooked = false, g_d3d11Tried = false;
bool g_d3d10Hooked = false, g_d3d10Tried = false;   // 2.21: only in a game joined at its start.
// 1.81: another tool wraps new swap chains (ReShade, Luma): Install's throwaway ones would be wrapped too.
bool g_wrapped = false;
thread_local int t_depth = 0;     // Inside a hooked creation or resize (DXGI may call its own hooked functions).
thread_local bool t_own = false;  // Flatline's own SetColorSpace1.

// {6B3F2C1E-7A44-4C2B-9E61-0F1A3D5C8B72}: the converted swap chain's state, kept as its private data.
constexpr GUID kChainKey{0x6b3f2c1e, 0x7a44, 0x4c2b, {0x9e, 0x61, 0x0f, 0x1a, 0x3d, 0x5c, 0x8b, 0x72}};
// 1.58: Phosphor's key for the swap chains its HDR output made scRGB (Phosphor's
// src/dx/hdr_output.cpp, kPhosphorKey). Phosphor shows the game, and so Flatline,
// the old 8-bit format, so the key is the only sign.
constexpr GUID kPhosphorKey{0x9d2e7a41, 0x3c5b, 0x4f18, {0xa6, 0x0d, 0x71, 0x2b, 0xe4, 0x95, 0x3f, 0xc8}};

bool HasPrivateInterface(IDXGISwapChain* swapChain, const GUID& key) {
    IUnknown* holder = nullptr;
    UINT size = sizeof(holder);
    if (!swapChain || FAILED(swapChain->GetPrivateData(key, &size, &holder)) || !holder) return false;
    holder->Release();
    return true;
}

constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr UINT kMaxBuffers = 16;

bool g_atStart = false;   // The hooks were in before the game's first swap chain, or its device waited for them (AllowHold).

} // namespace

// 2.19: the game's display is in HDR now, or nobody can tell. ReportHdr (pacer_dll.cpp) follows it once a second, from the game's first frame.
// Only for a game joined as it started: elsewhere a swap chain is only converted while the display is in HDR.
bool DisplayInHdr() {
    const core::PacerBlock* b = g_block;
    return !g_atStart || !b || b->testHdrDisplay || b->hdrDisplayOn;
}

namespace {

// Whether the window's display is in HDR, for PacerBlock::hdrDisplayOn. Asks Windows again only when a display changed.
int32_t DisplayState(HWND window) {
    static IDXGIFactory1* factory = nullptr;
    static HMONITOR monitor = nullptr;
    static int32_t state = -1;
    if (g_block && g_block->testHdrDisplay) return 1;
    if (!window) return -1;
    const HMONITOR on = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (factory && on == monitor && factory->IsCurrent()) return state;
    if (factory) factory->Release();
    factory = flatline::motion::NewDxgiFactory();
    monitor = on;
    bool hdr = false;
    state = factory && flatline::motion::PeakNitsForWindow(window, &hdr, nullptr, factory) > 0 ? (hdr ? 1 : 0) : -1;
    return state;
}

} // namespace

void FollowDisplay(HWND window, bool now) {
    static ULONGLONG checked = 0;
    const ULONGLONG ms = GetTickCount64();
    auto* b = g_block;
    if (!b || (!now && ms - checked < 1000)) return;
    checked = ms;
    if (const int32_t state = DisplayState(window); b->hdrDisplayOn != state) b->hdrDisplayOn = state;
}

void WriteState(int32_t state, int32_t reason) {
    core::PacerBlock* b = g_block;
    if (!b) return;
    if (b->sdrHdrState != state) b->sdrHdrState = state;
    if (b->sdrHdrReason != reason) b->sdrHdrReason = reason;
}

bool AtStart() { return g_atStart; }

namespace {

// The 8-bit SDR formats a swap chain is converted from, and their typeless family. The _SRGB ones (2.19) are older
// Direct3D 11 games' bitblt swap chains; the flip model doesn't take them, its 16-bit float buffers don't care.
bool Typeless8Bit(DXGI_FORMAT format, DXGI_FORMAT& typeless) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: typeless = DXGI_FORMAT_R8G8B8A8_TYPELESS; return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: typeless = DXGI_FORMAT_B8G8R8A8_TYPELESS; return true;
    default: return false;
    }
}

// The same bytes read as they are, without a curve.
DXGI_FORMAT Plain(DXGI_FORMAT format) {
    return format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM : format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : format;
}

bool IsFlip(DXGI_SWAP_EFFECT effect) { return effect == DXGI_SWAP_EFFECT_FLIP_DISCARD || effect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; }
// HDR needs the flip model: older Direct3D 11 games' bitblt swap chains move to
// it, as Windows' own "optimizations for windowed games" do.
DXGI_SWAP_EFFECT FlipEffect(DXGI_SWAP_EFFECT effect) {
    return effect == DXGI_SWAP_EFFECT_SEQUENTIAL ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : IsFlip(effect) ? effect : DXGI_SWAP_EFFECT_FLIP_DISCARD;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

D3D12_CPU_DESCRIPTOR_HANDLE CpuStart(ID3D12DescriptorHeap* heap) {
#if defined(_MSC_VER)
    return heap->GetCPUDescriptorHandleForHeapStart();
#else
    D3D12_CPU_DESCRIPTOR_HANDLE handle{};
    heap->GetCPUDescriptorHandleForHeapStart(&handle);
    return handle;
#endif
}
D3D12_GPU_DESCRIPTOR_HANDLE GpuStart(ID3D12DescriptorHeap* heap) {
#if defined(_MSC_VER)
    return heap->GetGPUDescriptorHandleForHeapStart();
#else
    D3D12_GPU_DESCRIPTOR_HANDLE handle{};
    heap->GetGPUDescriptorHandleForHeapStart(&handle);
    return handle;
#endif
}
D3D12_COMMAND_QUEUE_DESC QueueDesc(ID3D12CommandQueue* queue) {
#if defined(_MSC_VER)
    return queue->GetDesc();
#else
    D3D12_COMMAND_QUEUE_DESC d{};
    queue->GetDesc(&d);
    return d;
#endif
}

void** VTable(void* object) { return *static_cast<void***>(object); }

// ---------------------------------------------------------------------------
// The shader. Constants (b0) and two textures: the game's stand-in (t0) and
// the bright-scene amount (t1, 1 x 1). "Scene" writes this frame's amount from
// a 32 x 18 grid of the frame (core::SdrHdrSceneAmount, SdrHdrSmooth);
// "Expand" turns the frame into scRGB (1.0 = 80 nits; core::SdrHdrExpand).
// Shader model 4 (Direct3D 11, feature level 10_0 and up) and 5 (Direct3D 12).
// ---------------------------------------------------------------------------

const char kShader[] = R"(
cbuffer Params : register(b0) {
    float paper;    // SDR white, scRGB units.
    float peak;     // Brightest highlights, scRGB units.
    float budget;   // Bright-scene limit, scRGB units; 0 = off.
    float srgb;     // 1: sRGB curve, 0: gamma 2.2.
    float width;
    float height;
    float first;    // 1: no amount from an earlier frame yet.
    float colors;   // 1.51: 1 = "Bright colors" (brightness leans toward the brightest channel).
    float vivid;    // 2.19: the Colors slider, 1 = as the game drew them (core::SdrHdrColors).
    float3 unused;
};
Texture2D<float4> game : register(t0);
Texture2D<float> amountTex : register(t1);

float4 VS(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float3 Decode(float3 v) {
    v = saturate(v);
    if (srgb > 0.5) return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
    return pow(v, 2.2);
}

float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// 1.51: the brightness the curve works on. Bright colors: PumboAutoHDR's blend of
// luminance and the brightest channel (by MaxG3D), so saturated colors glow too.
float Bright(float3 c) {
    float y = Luma(c);
    if (colors < 0.5) return y;
    float m = max(c.r, max(c.g, c.b));
    return m + (y - m) * (2.0 / 3.0);
}

// PumboAutoHDR's shoulder (Filippo Tarpini, MIT): t^2.5 above the knee.
float Extra(float y) {
    if (peak <= paper || y <= 0.5) return 0;
    float t = (min(y, 1.0) - 0.5) / 0.5;
    return (peak - paper) * t * t * sqrt(t);
}

float Scene(float4 pos : SV_Position) : SV_Target {
    float target = 1;
    if (budget > 0) {
        float base = 0, extra = 0;
        [loop] for (int gy = 0; gy < 18; ++gy) {
            [loop] for (int gx = 0; gx < 32; ++gx) {
                int2 p = int2((gx + 0.5) * width / 32.0, (gy + 0.5) * height / 18.0);
                float3 c = Decode(game.Load(int3(p, 0)).rgb);
                base += Luma(c) * paper;
                float y = Bright(c);
                extra += y > 1e-6 ? Extra(y) * Luma(c) / y : 0;
            }
        }
        base /= 576.0;
        extra /= 576.0;
        target = extra > 0 ? saturate((budget - base) / extra) : 1;
    }
    if (first > 0.5) return target;
    float previous = amountTex.Load(int3(0, 0, 0));
    float rate = target < previous ? 0.25 : 0.05;
    return previous + (target - previous) * rate;
}

// 2.19: core::SdrHdrColors.
float3 Vivid(float3 c) {
    if (vivid <= 1.001) return c;
    static const float3x3 to2020 = {0.627404, 0.329283, 0.043313, 0.069097, 0.919540, 0.011362, 0.016391, 0.088013, 0.895595};
    static const float3x3 from2020 = {1.660491, -0.587641, -0.072850, -0.124550, 1.132900, -0.008349, -0.018151, -0.100579, 1.118730};
    float y = Luma(c);
    float top = max(max(peak, paper), max(c.r, max(c.g, c.b)));
    float3 wide = max(mul(to2020, y + (c - y) * vivid), 0);
    float most = max(wide.r, max(wide.g, wide.b));
    if (most > top) wide *= top / most;
    return mul(from2020, wide);
}

float4 Expand(float4 pos : SV_Position) : SV_Target {
    float3 c = Decode(game.Load(int3(int2(pos.xy), 0)).rgb);
    float y = Bright(c);
    float amount = amountTex.Load(int3(0, 0, 0));
    float outY = y * paper + amount * Extra(y);
    float3 o = y > 1e-6 ? c * (outY / y) : c * paper;
    return float4(Vivid(o), 1);
}
)";

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

struct Blobs { ID3DBlob* vs = nullptr; ID3DBlob* scene = nullptr; ID3DBlob* expand = nullptr; bool tried = false; };

// Compiled once per game and shader model (d3dcompiler_47.dll, as motion clarity does).
const Blobs* Shaders(bool sm5) {
    static Blobs s_blobs[2];
    Blobs& b = s_blobs[sm5 ? 1 : 0];
    if (!b.tried) {
        b.tried = true;
        HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
        auto compile = module ? reinterpret_cast<CompileFn>(GetProcAddress(module, "D3DCompile")) : nullptr;
        auto one = [&](const char* entry, const char* target, ID3DBlob** blob) {
            ID3DBlob* errors = nullptr;
            const HRESULT hr = compile(kShader, sizeof(kShader) - 1, "flatline-sdr-hdr", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
            SafeRelease(errors);
            return SUCCEEDED(hr) && *blob;
        };
        if (!compile || !one("VS", sm5 ? "vs_5_0" : "vs_4_0", &b.vs) || !one("Scene", sm5 ? "ps_5_0" : "ps_4_0", &b.scene) ||
            !one("Expand", sm5 ? "ps_5_0" : "ps_4_0", &b.expand)) {
            SafeRelease(b.vs); SafeRelease(b.scene); SafeRelease(b.expand);
        }
    }
    return b.vs && b.scene && b.expand ? &b : nullptr;
}

} // namespace

// What a Draw reads from the app's settings.
Constants ConstantsNow(UINT width, UINT height, bool first) {
    const core::PacerBlock* b = g_block;
    const bool hdr = DisplayInHdr();
    const bool on = b && b->sdrHdrOn && hdr;
    // On an SDR display (2.19) scRGB's 1.0 is white, and Windows puts the sRGB curve back: the game's picture as it was.
    const double paper = !hdr ? 80.0 : b && b->sdrHdrWhiteNits >= 80 ? b->sdrHdrWhiteNits : 200.0;
    // Turned off in the game: plain SDR at paper white until the swap chain is made again.
    const double peak = on && b->sdrHdrPeakNits > 0 ? b->sdrHdrPeakNits : paper;
    const double budget = on ? std::max(0, static_cast<int>(b->sdrHdrFullFrameNits)) : 0.0;
    Constants k{};
    k.paper = static_cast<float>(paper / 80.0);
    k.peak = static_cast<float>(peak / 80.0);
    k.budget = static_cast<float>(budget / 80.0);
    k.srgb = !hdr || (b && b->sdrHdrSrgb) ? 1.0f : 0.0f;
    k.width = static_cast<float>(width);
    k.height = static_cast<float>(height);
    k.first = first ? 1.0f : 0.0f;
    k.colors = on && b->sdrHdrHighlights == static_cast<int32_t>(core::SdrHdrHighlights::BrightColors) ? 1.0f : 0.0f;
    k.vivid = on && b->sdrHdrColors > core::kSdrHdrColorsDefault ? std::min<int>(b->sdrHdrColors, core::kSdrHdrColorsMax) / 100.0f : 1.0f;
    return k;
}

namespace {

// Stand-in buffers report the game's format. They are typeless (so the game can
// make _SRGB views of them, as it can of real swap chain buffers): the hooks on
// GetDesc put the game's format back for them and leave every other texture alone.
// ---------------------------------------------------------------------------

using D3D12GetDescFn = D3D12_RESOURCE_DESC*(STDMETHODCALLTYPE*)(void* self, D3D12_RESOURCE_DESC* out);   // Returns a struct: MSVC's hidden pointer.
using D3D12GetDesc1Fn = void*(STDMETHODCALLTYPE*)(void* self, void* out);                                // D3D12_RESOURCE_DESC1 starts the same.
using D3D11GetDescFn = void(STDMETHODCALLTYPE*)(void* self, D3D11_TEXTURE2D_DESC* out);                 // So does D3D11_TEXTURE2D_DESC1.
constexpr int kD3D12GetDesc = 10, kD3D12GetDesc1 = 16;   // ID3D12Resource::GetDesc, ID3D12Resource2::GetDesc1.
using D3D10GetDescFn = void(STDMETHODCALLTYPE*)(void* self, D3D10_TEXTURE2D_DESC* out);
constexpr int kD3D10GetDesc = 12;                        // ID3D10Texture2D::GetDesc.
constexpr int kD3D11GetDesc = 10, kD3D11GetDesc1 = 11;   // ID3D11Texture2D::GetDesc, ID3D11Texture2D1::GetDesc1.
constexpr GUID kIidD3D12Resource2{0xbe36ec3b, 0xea85, 0x4aeb, {0xa4, 0x5a, 0xe9, 0xd7, 0x64, 0x04, 0xa4, 0x95}};
constexpr GUID kIidTexture2D1{0x51218251, 0x1e33, 0x4617, {0x9c, 0xcb, 0x4d, 0x3a, 0x43, 0x67, 0xe7, 0xbb}};
D3D12GetDescFn g_d3d12GetDesc{};
D3D12GetDesc1Fn g_d3d12GetDesc1{};
D3D11GetDescFn g_d3d11GetDesc{}, g_d3d11GetDesc1{};
D3D10GetDescFn g_d3d10GetDesc{};

SRWLOCK g_lock = SRWLOCK_INIT;   // Chains.

class Chain;
Chain* g_chains[8]{};
std::atomic<int> g_chainCount{0};   // Games ask for descriptions often: nothing to look up without a converted swap chain.

DXGI_FORMAT StandInFormat(const void* resource);

D3D12_RESOURCE_DESC* STDMETHODCALLTYPE HookD3D12GetDesc(void* self, D3D12_RESOURCE_DESC* out) {
    D3D12_RESOURCE_DESC* const result = g_d3d12GetDesc(self, out);
    if (const DXGI_FORMAT format = StandInFormat(self); format != DXGI_FORMAT_UNKNOWN) out->Format = format;
    return result;
}
void* STDMETHODCALLTYPE HookD3D12GetDesc1(void* self, void* out) {
    void* const result = g_d3d12GetDesc1(self, out);
    if (const DXGI_FORMAT format = StandInFormat(self); format != DXGI_FORMAT_UNKNOWN) static_cast<D3D12_RESOURCE_DESC*>(out)->Format = format;
    return result;
}
void STDMETHODCALLTYPE HookD3D11GetDesc(void* self, D3D11_TEXTURE2D_DESC* out) {
    g_d3d11GetDesc(self, out);
    if (const DXGI_FORMAT format = out ? StandInFormat(self) : DXGI_FORMAT_UNKNOWN; format != DXGI_FORMAT_UNKNOWN) out->Format = format;
}
void STDMETHODCALLTYPE HookD3D11GetDesc1(void* self, D3D11_TEXTURE2D_DESC* out) {
    g_d3d11GetDesc1(self, out);
    if (const DXGI_FORMAT format = out ? StandInFormat(self) : DXGI_FORMAT_UNKNOWN; format != DXGI_FORMAT_UNKNOWN) out->Format = format;
}

void STDMETHODCALLTYPE HookD3D10GetDesc(void* self, D3D10_TEXTURE2D_DESC* out) {
    g_d3d10GetDesc(self, out);
    if (const DXGI_FORMAT format = out ? StandInFormat(self) : DXGI_FORMAT_UNKNOWN; format != DXGI_FORMAT_UNKNOWN) out->Format = format;
}

// Hooks both for the class of `object`, a throwaway texture or buffer. `newer` is the interface with the second one,
// which older systems don't have.
bool HookDescriptions(AddHookFn addHook, IUnknown* object, int slot, void* detour, void** original, const GUID& newer, int slot1, void* detour1, void** original1) {
    if (!addHook(VTable(object)[slot], detour, original)) return false;
    IUnknown* object1 = nullptr;
    if (FAILED(object->QueryInterface(newer, reinterpret_cast<void**>(&object1))) || !object1) return true;
    const bool ok = addHook(VTable(object1)[slot1], detour1, original1);
    object1->Release();
    return ok;
}

// ---------------------------------------------------------------------------
// Original functions. Swap chain functions have two slots: Direct3D 11 and 12
// swap chains can use different ones.
// ---------------------------------------------------------------------------

using GetBufferFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, REFIID, void**);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
using GetDescFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
using GetDesc1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, DXGI_SWAP_CHAIN_DESC1*);
using CheckColorSpaceFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE, UINT*);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using CreateForCoreWindowFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
using D3D12CreateRtvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using D3D12CreateSrvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using D3D11CreateRtvFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*, const D3D11_RENDER_TARGET_VIEW_DESC*, ID3D11RenderTargetView**);
using D3D11CreateSrvFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*, ID3D11ShaderResourceView**);

using D3D10CreateRtvFn = HRESULT(STDMETHODCALLTYPE*)(ID3D10Device*, ID3D10Resource*, const D3D10_RENDER_TARGET_VIEW_DESC*, ID3D10RenderTargetView**);
using D3D10CreateSrvFn = HRESULT(STDMETHODCALLTYPE*)(ID3D10Device*, ID3D10Resource*, const D3D10_SHADER_RESOURCE_VIEW_DESC*, ID3D10ShaderResourceView**);
using D3D10CreateSrv1Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D10Device1*, ID3D10Resource*, const D3D10_SHADER_RESOURCE_VIEW_DESC1*, ID3D10ShaderResourceView1**);

constexpr int kSlots = 2;
GetBufferFn g_getBuffer[kSlots]{};
ResizeBuffersFn g_resizeBuffers[kSlots]{};
ResizeBuffers1Fn g_resizeBuffers1[kSlots]{};
GetDescFn g_getDesc[kSlots]{};
GetDesc1Fn g_getDesc1[kSlots]{};
CheckColorSpaceFn g_checkColorSpace[kSlots]{};
void* g_getBufferTarget[kSlots]{};
void* g_resizeBuffersTarget[kSlots]{};
void* g_resizeBuffers1Target[kSlots]{};
void* g_getDescTarget[kSlots]{};
void* g_getDesc1Target[kSlots]{};
void* g_checkColorSpaceTarget[kSlots]{};
CreateSwapChainFn g_createSwapChain{};
CreateForHwndFn g_createForHwnd{};
CreateForCoreWindowFn g_createForCoreWindow{};
D3D12CreateRtvFn g_d3d12CreateRtv{};
D3D12CreateSrvFn g_d3d12CreateSrv{};
D3D11CreateRtvFn g_d3d11CreateRtv{};
D3D11CreateSrvFn g_d3d11CreateSrv{};
D3D10CreateRtvFn g_d3d10CreateRtv{};
D3D10CreateSrvFn g_d3d10CreateSrv{};
D3D10CreateSrv1Fn g_d3d10CreateSrv1{};

// The slot whose function `object`'s vtable entry `index` is (-1: not hooked).
int SlotOf(void* object, int index, void* const* targets) {
    void* fn = VTable(object)[index];
    for (int i = 0; i < kSlots; ++i) if (targets[i] && targets[i] == fn) return i;
    return -1;
}

HRESULT RealGetBuffer(IDXGISwapChain* swapChain, UINT index, REFIID riid, void** out) {
    const int slot = SlotOf(swapChain, 9, g_getBufferTarget);
    return slot >= 0 ? g_getBuffer[slot](swapChain, index, riid, out) : swapChain->GetBuffer(index, riid, out);
}
HRESULT RealDesc(IDXGISwapChain* swapChain, DXGI_SWAP_CHAIN_DESC* desc) {
    const int slot = SlotOf(swapChain, 12, g_getDescTarget);
    return slot >= 0 ? g_getDesc[slot](swapChain, desc) : swapChain->GetDesc(desc);
}
HRESULT RealResize(IDXGISwapChain* swapChain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    const int slot = SlotOf(swapChain, 13, g_resizeBuffersTarget);
    return slot >= 0 ? g_resizeBuffers[slot](swapChain, count, width, height, format, flags) : swapChain->ResizeBuffers(count, width, height, format, flags);
}

void SetSwapChainColorSpace(IDXGISwapChain* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace) {
    IDXGISwapChain3* chain3 = nullptr;
    if (FAILED(swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain3))) || !chain3) return;
    t_own = true;
    chain3->SetColorSpace1(colorSpace);   // Through Flatline's hook, which records it (color_space.h).
    t_own = false;
    chain3->Release();
}

// ---------------------------------------------------------------------------
// A converted swap chain.
// ---------------------------------------------------------------------------

class Chain {
public:
    virtual ~Chain() = default;
    void AddRef() { InterlockedIncrement(&m_refs); }
    void Release() { if (InterlockedDecrement(&m_refs) == 0) delete this; }

    IDXGISwapChain* swapChain = nullptr;   // Not held: the swap chain holds this (through Holder).
    DXGI_FORMAT typed = DXGI_FORMAT_UNKNOWN, typeless = DXGI_FORMAT_UNKNOWN;
    bool converted = true;      // False after the game switched to a format of its own (its own HDR).
    bool upgraded = false;      // A bitblt swap chain moved to the flip model; the game is shown its own.
    DXGI_SWAP_EFFECT gameEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    UINT gameCount = 0;         // The game's own buffer count (upgraded swap chains have at least 2).
    UINT width = 0, height = 0;

    virtual bool MakeStandIns() = 0;
    virtual void DropStandIns() = 0;
    virtual bool StandInsInUse() const = 0;
    // The stand-in the game gets for buffer `index` (not held), or null.
    virtual IUnknown* StandIn(UINT index) const = 0;
    virtual bool IsStandIn(const void* resource) const = 0;
    virtual void Draw() = 0;

protected:
    bool m_first = true;
    UINT64 m_frame = 0;

private:
    LONG m_refs = 1;
};

// ---------------------------------------------------------------------------
// Direct3D 12: stand-ins for every buffer, two passes on the game's queue.
// ---------------------------------------------------------------------------

class D3D12Chain final : public Chain {
public:
    bool Init(IDXGISwapChain* chain, ID3D12CommandQueue* queue, DXGI_FORMAT gameFormat) {
        swapChain = chain;
        typed = gameFormat;
        if (!Typeless8Bit(typed, typeless)) return false;
        m_queue = queue;
        m_queue->AddRef();
        if (FAILED(m_queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&m_dev))) || !m_dev) return false;
        if (FAILED(m_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&m_fence)))) return false;
        m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!m_event) return false;
        for (auto& c : m_cmds)
            if (FAILED(m_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&c.allocator)))) return false;
        if (FAILED(m_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_cmds[0].allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&m_list)))) return false;
        m_list->Close();
        D3D12_DESCRIPTOR_HEAP_DESC srvHeap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kMaxBuffers * 8, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kMaxBuffers + 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(m_dev->CreateDescriptorHeap(&srvHeap, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&m_srvHeap)))) return false;
        if (FAILED(m_dev->CreateDescriptorHeap(&rtvHeap, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&m_rtvHeap)))) return false;
        m_srvStep = m_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        m_rtvStep = m_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        if (!MakePipelines()) return false;
        // The bright-scene amount, ping-ponged between frames.
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC tex{};
        tex.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex.Width = 1; tex.Height = 1; tex.DepthOrArraySize = 1; tex.MipLevels = 1;
        tex.Format = DXGI_FORMAT_R32_FLOAT; tex.SampleDesc.Count = 1; tex.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        for (int i = 0; i < 2; ++i) {
            if (FAILED(m_dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &tex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                                      __uuidof(ID3D12Resource), reinterpret_cast<void**>(&m_amount[i])))) return false;
            g_d3d12CreateRtv(m_dev, m_amount[i], nullptr, Rtv(kMaxBuffers + i));
        }
        return MakeStandIns();
    }

    ~D3D12Chain() override {
        WaitIdle();
        DropStandIns();
        for (auto& a : m_amount) SafeRelease(a);
        SafeRelease(m_list);
        for (auto& c : m_cmds) SafeRelease(c.allocator);
        SafeRelease(m_scenePso); SafeRelease(m_expandPso); SafeRelease(m_root);
        SafeRelease(m_srvHeap); SafeRelease(m_rtvHeap); SafeRelease(m_fence);
        if (m_event) CloseHandle(m_event);
        SafeRelease(m_dev); SafeRelease(m_queue);
    }

    // Stand-ins for the swap chain's buffers as they are now.
    bool MakeStandIns() override {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (FAILED(RealDesc(swapChain, &desc))) return false;
        m_count = desc.BufferCount;
        width = desc.BufferDesc.Width;
        height = desc.BufferDesc.Height;
        if (!m_count || !width || !height || m_count > kMaxBuffers) { m_count = 0; return false; }
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC tex{};
        tex.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex.Width = width; tex.Height = height; tex.DepthOrArraySize = 1; tex.MipLevels = 1;
        tex.Format = typeless; tex.SampleDesc.Count = 1; tex.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        bool ok = true;
        for (UINT i = 0; i < m_count && ok; ++i) {
            // Swap chain buffers start in the PRESENT (COMMON) state; so do these. Not under the lock: another tool's hook
            // may ask the new one for its description, which takes it.
            ID3D12Resource* made = nullptr;
            ok = SUCCEEDED(m_dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &tex, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                          __uuidof(ID3D12Resource), reinterpret_cast<void**>(&made)));
            AcquireSRWLockExclusive(&g_lock);
            m_standIn[i] = made;
            ReleaseSRWLockExclusive(&g_lock);
        }
        if (!ok) { DropStandIns(); return false; }
        // Two tables per buffer and frame parity: [stand-in, previous amount] for Scene, [stand-in, this amount] for Expand.
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = Plain(typed);
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        D3D12_SHADER_RESOURCE_VIEW_DESC amount = view;
        amount.Format = DXGI_FORMAT_R32_FLOAT;
        for (UINT i = 0; i < m_count; ++i) {
            for (int parity = 0; parity < 2; ++parity) {
                for (int pass = 0; pass < 2; ++pass) {
                    const UINT table = Table(i, parity, pass);
                    g_d3d12CreateSrv(m_dev, m_standIn[i], &view, Srv(table));
                    g_d3d12CreateSrv(m_dev, m_amount[pass == 0 ? 1 - parity : parity], &amount, Srv(table + 1));
                }
            }
        }
        m_first = true;
        return true;
    }

    void DropStandIns() override {
        WaitIdle();
        ID3D12Resource* old[kMaxBuffers]{};
        AcquireSRWLockExclusive(&g_lock);
        std::swap(old, m_standIn);
        m_count = 0;
        ReleaseSRWLockExclusive(&g_lock);
        for (auto*& s : old) SafeRelease(s);
    }

    // The game still holds a stand-in (DXGI refuses a resize then, too).
    bool StandInsInUse() const override {
        for (UINT i = 0; i < m_count; ++i) {
            if (!m_standIn[i]) continue;
            m_standIn[i]->AddRef();
            if (m_standIn[i]->Release() > 1) return true;
        }
        return false;
    }

    IUnknown* StandIn(UINT index) const override { return index < m_count ? m_standIn[index] : nullptr; }
    bool IsStandIn(const void* resource) const override {
        for (UINT i = 0; i < m_count; ++i) if (m_standIn[i] == resource) return true;
        return false;
    }

    // Draws the HDR frame from the current stand-in into the current real buffer.
    void Draw() override {
        IDXGISwapChain3* chain3 = nullptr;
        if (FAILED(swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain3))) || !chain3) return;
        const UINT index = chain3->GetCurrentBackBufferIndex();
        chain3->Release();
        if (index >= m_count || !m_standIn[index]) return;
        ID3D12Resource* real = nullptr;
        if (FAILED(RealGetBuffer(swapChain, index, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&real))) || !real) return;
        Cmd& c = m_cmds[m_next % std::size(m_cmds)];
        if (m_fence->GetCompletedValue() < c.fence) {
            m_fence->SetEventOnCompletion(c.fence, m_event);
            WaitForSingleObject(m_event, 1000);
        }
        if (FAILED(c.allocator->Reset()) || FAILED(m_list->Reset(c.allocator, nullptr))) { real->Release(); return; }
        const Constants k = ConstantsNow(width, height, m_first);
        const int parity = static_cast<int>(m_frame & 1);
        ID3D12GraphicsCommandList* list = m_list;
        D3D12_RESOURCE_BARRIER begin[2]{Transition(m_standIn[index], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                        Transition(m_amount[parity], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list->ResourceBarrier(2, begin);
        list->SetGraphicsRootSignature(m_root);
        ID3D12DescriptorHeap* heaps[]{m_srvHeap};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRoot32BitConstants(0, sizeof(Constants) / 4, &k, 0);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        // This frame's bright-scene amount.
        {
            const D3D12_CPU_DESCRIPTOR_HANDLE rtv = Rtv(kMaxBuffers + parity);
            D3D12_VIEWPORT viewport{0, 0, 1, 1, 0, 1};
            D3D12_RECT scissor{0, 0, 1, 1};
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &scissor);
            list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            list->SetGraphicsRootDescriptorTable(1, Gpu(Table(index, parity, 0)));
            list->SetPipelineState(m_scenePso);
            list->DrawInstanced(3, 1, 0, 0);
        }
        D3D12_RESOURCE_BARRIER middle[2]{Transition(m_amount[parity], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                         Transition(real, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list->ResourceBarrier(2, middle);
        // The HDR frame.
        {
            const D3D12_CPU_DESCRIPTOR_HANDLE rtv = Rtv(index);
            D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
            rtvDesc.Format = kHdrFormat;
            rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            g_d3d12CreateRtv(m_dev, real, &rtvDesc, rtv);
            D3D12_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
            D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &scissor);
            list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            list->SetGraphicsRootDescriptorTable(1, Gpu(Table(index, parity, 1)));
            list->SetPipelineState(m_expandPso);
            list->DrawInstanced(3, 1, 0, 0);
        }
        D3D12_RESOURCE_BARRIER end[2]{Transition(real, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT),
                                      Transition(m_standIn[index], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON)};
        list->ResourceBarrier(2, end);
        if (SUCCEEDED(list->Close())) {
            ID3D12CommandList* lists[]{list};
            m_queue->ExecuteCommandLists(1, lists);
            c.fence = ++m_fenceValue;
            m_queue->Signal(m_fence, c.fence);
            ++m_next;
            ++m_frame;
            m_first = false;
        }
        real->Release();
    }

private:
    struct Cmd { ID3D12CommandAllocator* allocator = nullptr; UINT64 fence = 0; };

    void WaitIdle() {
        if (!m_fence || !m_fenceValue || m_fence->GetCompletedValue() >= m_fenceValue) return;
        m_fence->SetEventOnCompletion(m_fenceValue, m_event);
        WaitForSingleObject(m_event, 2000);
    }

    static UINT Table(UINT buffer, int parity, int pass) { return ((buffer * 2 + static_cast<UINT>(parity)) * 2 + static_cast<UINT>(pass)) * 2; }
    D3D12_CPU_DESCRIPTOR_HANDLE Srv(UINT i) const { return D3D12_CPU_DESCRIPTOR_HANDLE{CpuStart(m_srvHeap).ptr + static_cast<SIZE_T>(i) * m_srvStep}; }
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(UINT i) const { return D3D12_GPU_DESCRIPTOR_HANDLE{GpuStart(m_srvHeap).ptr + static_cast<UINT64>(i) * m_srvStep}; }
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(UINT i) const { return D3D12_CPU_DESCRIPTOR_HANDLE{CpuStart(m_rtvHeap).ptr + static_cast<SIZE_T>(i) * m_rtvStep}; }

    bool MakePipelines() {
        const Blobs* blobs = Shaders(true);
        if (!blobs) return false;
        using SerializeFn = HRESULT(WINAPI*)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);
        HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
        auto serialize = d3d12 ? reinterpret_cast<SerializeFn>(GetProcAddress(d3d12, "D3D12SerializeRootSignature")) : nullptr;
        if (!serialize) return false;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.Num32BitValues = sizeof(Constants) / 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &range;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rootDesc{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ID3DBlob* blob = nullptr;
        ID3DBlob* errors = nullptr;
        HRESULT hr = serialize(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        SafeRelease(errors);
        if (FAILED(hr)) return false;
        hr = m_dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&m_root));
        SafeRelease(blob);
        if (FAILED(hr)) return false;
        auto pipeline = [&](ID3DBlob* ps, DXGI_FORMAT format, ID3D12PipelineState** out) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature = m_root;
            pso.VS = {blobs->vs->GetBufferPointer(), blobs->vs->GetBufferSize()};
            pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            pso.SampleMask = 0xFFFFFFFFu;
            pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pso.RasterizerState.DepthClipEnable = TRUE;
            pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.NumRenderTargets = 1;
            pso.RTVFormats[0] = format;
            pso.SampleDesc.Count = 1;
            return SUCCEEDED(m_dev->CreateGraphicsPipelineState(&pso, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(out)));
        };
        return pipeline(blobs->scene, DXGI_FORMAT_R32_FLOAT, &m_scenePso) && pipeline(blobs->expand, kHdrFormat, &m_expandPso);
    }

    ID3D12Device* m_dev = nullptr;
    ID3D12CommandQueue* m_queue = nullptr;
    ID3D12Fence* m_fence = nullptr;
    HANDLE m_event = nullptr;
    UINT64 m_fenceValue = 0;
    Cmd m_cmds[4];
    UINT m_next = 0;
    ID3D12GraphicsCommandList* m_list = nullptr;
    ID3D12DescriptorHeap* m_srvHeap = nullptr;
    ID3D12DescriptorHeap* m_rtvHeap = nullptr;
    UINT m_srvStep = 0, m_rtvStep = 0;
    ID3D12RootSignature* m_root = nullptr;
    ID3D12PipelineState* m_scenePso = nullptr;
    ID3D12PipelineState* m_expandPso = nullptr;
    ID3D12Resource* m_amount[2]{};
    ID3D12Resource* m_standIn[kMaxBuffers]{};
    UINT m_count = 0;
};

// ---------------------------------------------------------------------------
// Direct3D 11: one stand-in (a Direct3D 11 game only draws into buffer 0),
// drawn on the immediate context in Flatline's own device context state, so
// the game's state is untouched. A Direct3D 10 game's device (2.21) is the same
// one underneath: it draws as Direct3D 11 while that state is in.
// ---------------------------------------------------------------------------

class D3D11Chain final : public Chain {
public:
    // `device10`: the same device, for a Direct3D 10 game; else null.
    bool Init(IDXGISwapChain* chain, ID3D11Device* device, ID3D10Device* device10, DXGI_FORMAT gameFormat, UINT bufferUsage) {
        swapChain = chain;
        typed = gameFormat;
        m_usage = bufferUsage;
        if (!Typeless8Bit(typed, typeless)) return false;
        m_dev = device;
        m_dev->AddRef();
        m_dev10 = device10;
        if (m_dev10) m_dev10->AddRef();
        if (FAILED(m_dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&m_dev1))) || !m_dev1) return false;
        m_dev->GetImmediateContext(&m_ctx);
        if (!m_ctx || FAILED(m_ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&m_ctx1))) || !m_ctx1) return false;
        const D3D_FEATURE_LEVEL level = m_dev->GetFeatureLevel();
        if (level < D3D_FEATURE_LEVEL_10_0) return false;
        D3D_FEATURE_LEVEL chosen{};
        if (FAILED(m_dev1->CreateDeviceContextState(ContextStateFlags(m_dev), &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), &chosen, &m_state))) return false;
        const Blobs* blobs = Shaders(false);
        if (!blobs) return false;
        if (FAILED(m_dev->CreateVertexShader(blobs->vs->GetBufferPointer(), blobs->vs->GetBufferSize(), nullptr, &m_vs)) ||
            FAILED(m_dev->CreatePixelShader(blobs->scene->GetBufferPointer(), blobs->scene->GetBufferSize(), nullptr, &m_scene)) ||
            FAILED(m_dev->CreatePixelShader(blobs->expand->GetBufferPointer(), blobs->expand->GetBufferSize(), nullptr, &m_expand))) return false;
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(Constants);
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_dev->CreateBuffer(&cb, nullptr, &m_cb))) return false;
        D3D11_TEXTURE2D_DESC tex{};
        tex.Width = 1; tex.Height = 1; tex.MipLevels = 1; tex.ArraySize = 1;
        tex.Format = DXGI_FORMAT_R32_FLOAT; tex.SampleDesc.Count = 1; tex.Usage = D3D11_USAGE_DEFAULT;
        tex.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        for (int i = 0; i < 2; ++i) {
            if (FAILED(m_dev->CreateTexture2D(&tex, nullptr, &m_amount[i])) ||
                FAILED(m_dev->CreateRenderTargetView(m_amount[i], nullptr, &m_amountRtv[i])) ||
                FAILED(m_dev->CreateShaderResourceView(m_amount[i], nullptr, &m_amountSrv[i]))) return false;
        }
        return MakeStandIns();
    }

    ~D3D11Chain() override {
        DropStandIns();
        for (int i = 0; i < 2; ++i) { SafeRelease(m_amountSrv[i]); SafeRelease(m_amountRtv[i]); SafeRelease(m_amount[i]); }
        SafeRelease(m_cb); SafeRelease(m_expand); SafeRelease(m_scene); SafeRelease(m_vs); SafeRelease(m_state);
        SafeRelease(m_ctx1); SafeRelease(m_ctx); SafeRelease(m_dev1); SafeRelease(m_dev10); SafeRelease(m_dev);
    }

    bool MakeStandIns() override {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (FAILED(RealDesc(swapChain, &desc))) return false;
        width = desc.BufferDesc.Width;
        height = desc.BufferDesc.Height;
        if (!width || !height) return false;
        D3D11_TEXTURE2D_DESC tex{};
        tex.Width = width; tex.Height = height; tex.MipLevels = 1; tex.ArraySize = 1;
        tex.Format = typeless; tex.SampleDesc.Count = 1; tex.Usage = D3D11_USAGE_DEFAULT;
        tex.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | ((m_usage & DXGI_USAGE_UNORDERED_ACCESS) ? D3D11_BIND_UNORDERED_ACCESS : 0u);
        if (FAILED(m_dev->CreateTexture2D(&tex, nullptr, &m_standIn))) { m_standIn = nullptr; return false; }
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = Plain(typed);
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        if (FAILED(m_dev->CreateShaderResourceView(m_standIn, &view, &m_standInSrv))) { DropStandIns(); return false; }
        if (m_dev10 && FAILED(m_standIn->QueryInterface(__uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&m_standIn10)))) { m_standIn10 = nullptr; DropStandIns(); return false; }
        m_held = Held();
        AcquireSRWLockExclusive(&g_lock);
        m_ready = true;
        ReleaseSRWLockExclusive(&g_lock);
        m_first = true;
        return true;
    }

    void DropStandIns() override {
        // Every reference to the real buffer goes too: DXGI resizes only when none is left.
        SafeRelease(m_realRtv);
        SafeRelease(m_real);
        // Our own context state binds nothing between frames; a flush lets D3D11
        // destroy the released views now, so the resize that follows can succeed.
        // (Never ClearState here: the game's state is the one in use.)
        Flush();
        AcquireSRWLockExclusive(&g_lock);
        m_ready = false;
        ReleaseSRWLockExclusive(&g_lock);
        SafeRelease(m_standInSrv);
        SafeRelease(m_standIn10);
        SafeRelease(m_standIn);
    }

    bool StandInsInUse() const override {
        if (!m_standIn) return false;
        if (Held() <= m_held) return false;
        Flush();   // 2.19: a view the game let go of just now may still be waiting to be destroyed.
        return Held() > m_held;
    }

    IUnknown* StandIn(UINT index) const override { return index == 0 && m_ready ? m_standIn : nullptr; }
    bool IsStandIn(const void* resource) const override { return m_ready && (resource == m_standIn || resource == m_standIn10); }

    void Draw() override {
        if (!m_ready) return;
        ID3D11Texture2D* real = nullptr;
        if (FAILED(RealGetBuffer(swapChain, 0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&real))) || !real) return;
        if (real != m_real) {
            SafeRelease(m_realRtv);
            SafeRelease(m_real);
            D3D11_RENDER_TARGET_VIEW_DESC rtv{};
            rtv.Format = kHdrFormat;
            rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            if (FAILED(m_dev->CreateRenderTargetView(real, &rtv, &m_realRtv))) { m_realRtv = nullptr; real->Release(); return; }
            m_real = real;
            m_real->AddRef();
        }
        real->Release();
        ID3DDeviceContextState* previous = nullptr;
        m_ctx1->SwapDeviceContextState(m_state, &previous);
        const Constants k = ConstantsNow(width, height, m_first);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { memcpy(mapped.pData, &k, sizeof(k)); m_ctx->Unmap(m_cb, 0); }
        const int parity = static_cast<int>(m_frame & 1);
        m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_ctx->VSSetShader(m_vs, nullptr, 0);
        m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
        // This frame's bright-scene amount.
        D3D11_VIEWPORT one{0, 0, 1, 1, 0, 1};
        m_ctx->RSSetViewports(1, &one);
        m_ctx->OMSetRenderTargets(1, &m_amountRtv[parity], nullptr);
        ID3D11ShaderResourceView* sceneViews[2]{m_standInSrv, m_amountSrv[1 - parity]};
        m_ctx->PSSetShaderResources(0, 2, sceneViews);
        m_ctx->PSSetShader(m_scene, nullptr, 0);
        m_ctx->Draw(3, 0);
        // The HDR frame.
        ID3D11ShaderResourceView* none[2]{};
        m_ctx->PSSetShaderResources(0, 2, none);
        D3D11_VIEWPORT full{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        m_ctx->RSSetViewports(1, &full);
        m_ctx->OMSetRenderTargets(1, &m_realRtv, nullptr);
        ID3D11ShaderResourceView* expandViews[2]{m_standInSrv, m_amountSrv[parity]};
        m_ctx->PSSetShaderResources(0, 2, expandViews);
        m_ctx->PSSetShader(m_expand, nullptr, 0);
        m_ctx->Draw(3, 0);
        m_ctx->PSSetShaderResources(0, 2, none);
        ID3D11RenderTargetView* noTarget = nullptr;
        m_ctx->OMSetRenderTargets(1, &noTarget, nullptr);
        m_ctx1->SwapDeviceContextState(previous, nullptr);
        SafeRelease(previous);
        ++m_frame;
        m_first = false;
    }

private:
    ULONG Held() const { m_standIn->AddRef(); return m_standIn->Release(); }
    void Flush() const {
        if (m_dev10) m_dev10->Flush();   // The Direct3D 11 one does nothing there.
        else if (m_ctx) m_ctx->Flush();
    }

    UINT m_usage = 0;
    bool m_ready = false;
    ID3D11Device* m_dev = nullptr;
    ID3D10Device* m_dev10 = nullptr;
    ID3D11Device1* m_dev1 = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    ID3D11DeviceContext1* m_ctx1 = nullptr;
    ID3DDeviceContextState* m_state = nullptr;
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_scene = nullptr;
    ID3D11PixelShader* m_expand = nullptr;
    ID3D11Buffer* m_cb = nullptr;
    ID3D11Texture2D* m_amount[2]{};
    ID3D11RenderTargetView* m_amountRtv[2]{};
    ID3D11ShaderResourceView* m_amountSrv[2]{};
    ID3D11Texture2D* m_standIn = nullptr;
    ID3D10Texture2D* m_standIn10 = nullptr;   // The same texture, as a Direct3D 10 game sees it.
    ULONG m_held = 0;                         // References to it that are Flatline's.
    ID3D11ShaderResourceView* m_standInSrv = nullptr;
    ID3D11Texture2D* m_real = nullptr;
    ID3D11RenderTargetView* m_realRtv = nullptr;
};

class OwnPicture11 final : public OwnPicture {
public:
    ~OwnPicture11() override { m_chain->Release(); }
    bool Init(IDXGISwapChain* swapChain, ID3D11Device* device) { return m_chain->Init(swapChain, device, nullptr, DXGI_FORMAT_B8G8R8A8_UNORM, 0); }
    ID3D11Texture2D* Input() const override { return static_cast<ID3D11Texture2D*>(m_chain->StandIn(0)); }
    void Draw() override { m_chain->Draw(); }

private:
    D3D11Chain* m_chain = new D3D11Chain();
};

// Under g_lock (shared or exclusive).
DXGI_FORMAT StandInFormatLocked(const void* resource) {
    for (Chain* c : g_chains)
        if (c && c->IsStandIn(resource)) return c->typed;
    return DXGI_FORMAT_UNKNOWN;
}

DXGI_FORMAT StandInFormat(const void* resource) {
    if (!resource || g_chainCount.load(std::memory_order_acquire) == 0) return DXGI_FORMAT_UNKNOWN;
    AcquireSRWLockShared(&g_lock);
    const DXGI_FORMAT format = StandInFormatLocked(resource);
    ReleaseSRWLockShared(&g_lock);
    return format;
}

Chain* Find(const void* swapChain) {
    if (!swapChain) return nullptr;
    AcquireSRWLockShared(&g_lock);
    Chain* found = nullptr;
    for (Chain* c : g_chains) if (c && c->swapChain == swapChain) found = c;
    ReleaseSRWLockShared(&g_lock);
    return found;
}

Chain* FindConverted(const void* swapChain) {
    Chain* c = Find(swapChain);
    return c && c->converted ? c : nullptr;
}

void Unregister(Chain* chain) {
    AcquireSRWLockExclusive(&g_lock);
    for (Chain*& c : g_chains) if (c == chain) { c = nullptr; --g_chainCount; }
    ReleaseSRWLockExclusive(&g_lock);
}

// The swap chain's private data: the registry entry and the Chain go when the
// swap chain lets go of it.
class Holder final : public IUnknown {
public:
    explicit Holder(Chain* chain) : m_chain(chain) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown)) { *out = static_cast<IUnknown*>(this); AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG refs = InterlockedDecrement(&m_refs);
        if (refs == 0) {
            Unregister(m_chain);
            m_chain->Release();
            delete this;
        }
        return static_cast<ULONG>(refs);
    }
private:
    LONG m_refs = 1;
    Chain* m_chain;
};

} // namespace

std::unique_ptr<OwnPicture> OwnPicture::Make(IDXGISwapChain* swapChain, ID3D11Device* device) {
    auto picture = std::make_unique<OwnPicture11>();
    if (!picture->Init(swapChain, device)) return nullptr;
    SetSwapChainColorSpace(swapChain, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
    return picture;
}

// A Direct3D DLL from the game's folder that runs on Vulkan (DXVK, vkd3d-proton).
// ReShade, Special K and other proxies with the same file name aren't one:
// they pass the calls on to Windows' own DLL and don't need Vulkan.
bool OnVulkan(const wchar_t* name) {
    HMODULE module = GetModuleHandleW(name);
    if (!module || !GetModuleHandleW(L"vulkan-1.dll")) return false;
    if (GetProcAddress(module, "ReShadeRegisterAddon") || GetProcAddress(module, "SK_GetDLLRole")) return false;
    wchar_t path[MAX_PATH]{}, system[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    return n && GetModuleFileNameW(module, path, MAX_PATH) && _wcsnicmp(path, system, n) != 0;
}

int32_t ToolReason() {
    if (GetModuleHandleW(L"sl.dlss_g.dll") || GetModuleHandleW(L"nvngx_dlssg.dll")) return core::kSdrHdrReasonFrameGeneration;
    HMODULE modules[1024];
    DWORD needed = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) {
        const DWORD n = std::min<DWORD>(needed / sizeof(HMODULE), static_cast<DWORD>(std::size(modules)));
        for (DWORD i = 0; i < n; ++i) {
            wchar_t name[MAX_PATH]{};
            if (!K32GetModuleBaseNameW(GetCurrentProcess(), modules[i], name, MAX_PATH)) continue;
            std::wstring lower = name;
            for (auto& ch : lower) ch = static_cast<wchar_t>(towlower(ch));
            const auto tool = core::HdrToolFromModule(lower);
            if (!tool) continue;
            return *tool == core::HdrTool::SpecialK ? core::kSdrHdrReasonSpecialK : core::kSdrHdrReasonHdrMod;
        }
    }
    return core::kSdrHdrReasonNone;
}

namespace {

// Why SDR to HDR must stay off in this game, or kSdrHdrReasonNone.
int32_t BlockedReason(bool d3d12) {
    if (const int32_t tool = ToolReason()) return tool;
    if (d3d12 && OnVulkan(L"d3d12.dll")) return core::kSdrHdrReasonVkd3d;
    if (!d3d12 && (OnVulkan(L"d3d11.dll") || OnVulkan(L"d3d10core.dll"))) return core::kSdrHdrReasonDxvk;
    return core::kSdrHdrReasonNone;
}

// Windows HDR on for the display `window` is on (true when it can't tell).
// 1.58: read through a new DXGI factory. The game's own factory keeps what the
// display was like when the game made it, so Windows HDR turned on later (by
// Phosphor, or by hand) read as off and SDR to HDR never started.
bool DisplayHdr(IUnknown* factoryUnknown, HWND window) {
    (void)factoryUnknown;
    if (!window || (g_block && g_block->testHdrDisplay)) return true;
    bool hdr = false;
    if (flatline::motion::PeakNitsForWindow(window, &hdr) <= 0) return true;
    return hdr;
}

// The device a new swap chain is for: a Direct3D 12 queue or a Direct3D 11 device, also a Direct3D 10 game's (held).
struct Target {
    ID3D12CommandQueue* queue = nullptr;
    ID3D11Device* device = nullptr;
    ID3D10Device* device10 = nullptr;
    ~Target() { SafeRelease(queue); SafeRelease(device); SafeRelease(device10); }
};

// The game's Direct3D 10 device (held), where SDR to HDR works in it: a game joined at its start.
ID3D10Device* Direct3D10Device(IUnknown* device) {
    ID3D10Device* d3d10 = nullptr;
    if (!g_atStart || FAILED(device->QueryInterface(__uuidof(ID3D10Device), reinterpret_cast<void**>(&d3d10)))) return nullptr;
    return d3d10;
}

struct Shape {
    DXGI_FORMAT format;
    UINT samples;
    BOOL stereo;
    UINT flags;
    DXGI_SWAP_EFFECT effect;
};

// A Vulkan or OpenGL driver called. Looked up once per call site.
bool DriverCalled(void* caller) {
    thread_local void* s_caller = nullptr;
    thread_local bool s_driver = false;
    if (caller == s_caller) return s_driver;
    HMODULE module = nullptr;
    wchar_t path[MAX_PATH]{};
    s_driver = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(caller), &module) &&
               GetModuleFileNameW(module, path, MAX_PATH) && core::IsVulkanOrOpenGlDriver(std::wstring_view(path).substr(std::wstring_view(path).find_last_of(L'\\') + 1));
    s_caller = caller;
    return s_driver;
}

// Whether to make a new swap chain HDR.
bool ShouldConvert(IUnknown* device, const Shape& shape, IUnknown* factory, HWND window, Target& target) {
    if (t_depth > 0 || !Wanted() || !device) return false;
    bool d3d12 = false;
    if (SUCCEEDED(device->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&target.queue))) && target.queue) {
        if (!g_d3d12Hooked) { WriteState(core::kSdrHdrFailed); return false; }
        d3d12 = true;
        if (QueueDesc(target.queue).Type != D3D12_COMMAND_LIST_TYPE_DIRECT) { WriteState(core::kSdrHdrUnsupported, core::kSdrHdrReasonFormat); return false; }
    } else {
        target.queue = nullptr;
        target.device = Direct3D11Device(device);
        if (!target.device && (target.device10 = Direct3D10Device(device)) != nullptr &&
            FAILED(device->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&target.device)))) target.device = nullptr;
        if (target.device && !(target.device10 ? g_d3d10Hooked : g_d3d11Hooked)) { WriteState(core::kSdrHdrFailed); return false; }
        if (!target.device || target.device->GetFeatureLevel() < D3D_FEATURE_LEVEL_10_0) {
            SafeRelease(target.device);
            WriteState(core::kSdrHdrUnsupported, core::kSdrHdrReasonApi);
            return false;
        }
    }
    if (g_block) g_block->sdrHdrSeen = (g_atStart ? 1u : 0u) | (static_cast<uint32_t>(shape.format) & 0xFF) << 8 | static_cast<uint32_t>(shape.effect) << 16;
    DXGI_FORMAT typeless{};
    if (shape.samples != 1 || shape.stereo || (shape.flags & DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE)) {
        WriteState(core::kSdrHdrUnsupported, core::kSdrHdrReasonFormat);
        return false;
    }
    if (!Typeless8Bit(shape.format, typeless)) {
        // 10-bit or 16-bit: the game makes HDR (or a 10-bit picture) itself.
        const bool hdr = shape.format == kHdrFormat;
        WriteState(hdr ? core::kSdrHdrNativeHdr : core::kSdrHdrUnsupported, hdr ? core::kSdrHdrReasonNone : core::kSdrHdrReasonFormat);
        return false;
    }
    if (const int32_t reason = BlockedReason(d3d12)) { WriteState(core::kSdrHdrBlocked, reason); return false; }
    // 2.19: a game joined as it starts is converted whatever the display shows: Windows HDR may still be on its way on.
    if (!g_atStart && !DisplayHdr(factory, window)) { WriteState(core::kSdrHdrDisplaySdr); return false; }
    return true;
}

// The swap chain was just made (or resized) 16-bit float on the flip model:
// give it its stand-ins. False: it is put back to the game's format.
bool Convert(IDXGISwapChain* swapChain, Target& target, DXGI_FORMAT gameFormat, DXGI_SWAP_EFFECT gameEffect, UINT gameCount, UINT usage) {
    Chain* chain = nullptr;
    bool ok = false;
    if (target.queue) {
        auto* c = new D3D12Chain();
        chain = c;
        ok = c->Init(swapChain, target.queue, gameFormat);
    } else if (target.device) {
        auto* c = new D3D11Chain();
        chain = c;
        ok = c->Init(swapChain, target.device, target.device10, gameFormat, usage);
    }
    if (chain) {
        chain->gameEffect = gameEffect;
        chain->gameCount = gameCount;
        chain->upgraded = !IsFlip(gameEffect);
    }
    if (ok) {
        AcquireSRWLockExclusive(&g_lock);
        ok = false;
        for (Chain*& slot : g_chains) if (!slot) { slot = chain; ++g_chainCount; ok = true; break; }
        ReleaseSRWLockExclusive(&g_lock);
    }
    if (ok) {
        auto* holder = new Holder(chain);   // Takes the creation reference.
        ok = SUCCEEDED(swapChain->SetPrivateDataInterface(kChainKey, holder));
        holder->Release();                  // The swap chain holds it now (or it went, and took the chain with it).
    } else if (chain) {
        chain->Release();
    }
    if (!ok) {
        // Back to the game's own format (the flip model stays: DXGI can't change that on a resize).
        DXGI_SWAP_CHAIN_DESC desc{};
        RealDesc(swapChain, &desc);
        ++t_depth;
        RealResize(swapChain, 0, 0, 0, Plain(gameFormat), desc.Flags);
        --t_depth;
        SetSwapChainColorSpace(swapChain, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        WriteState(core::kSdrHdrFailed);
        return false;
    }
    SetSwapChainColorSpace(swapChain, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
    WriteState(core::kSdrHdrRunning);
    return true;
}

// ---------------------------------------------------------------------------
// Hooks: swap chain creation.
// ---------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE HookCreateSwapChain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out) {
    Target target;
    if (!desc || !out || DriverCalled(_ReturnAddress()) || !ShouldConvert(device, {desc->BufferDesc.Format, desc->SampleDesc.Count, FALSE, desc->Flags, desc->SwapEffect}, factory, desc->OutputWindow, target))
        return g_createSwapChain(factory, device, desc, out);
    DXGI_SWAP_CHAIN_DESC hdr = *desc;
    hdr.BufferDesc.Format = kHdrFormat;
    hdr.SwapEffect = FlipEffect(desc->SwapEffect);
    hdr.BufferCount = std::max<UINT>(desc->BufferCount, 2);
    ++t_depth;
    HRESULT hr = g_createSwapChain(factory, device, &hdr, out);
    --t_depth;
    if (FAILED(hr) || !*out) hr = g_createSwapChain(factory, device, desc, out);
    else Convert(*out, target, desc->BufferDesc.Format, desc->SwapEffect, desc->BufferCount, desc->BufferUsage);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateForHwnd(IDXGIFactory2* factory, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* restrict, IDXGISwapChain1** out) {
    Target target;
    if (!desc || !out || DriverCalled(_ReturnAddress()) || !ShouldConvert(device, {desc->Format, desc->SampleDesc.Count, desc->Stereo, desc->Flags, desc->SwapEffect}, factory, window, target))
        return g_createForHwnd(factory, device, window, desc, fullscreen, restrict, out);
    DXGI_SWAP_CHAIN_DESC1 hdr = *desc;
    hdr.Format = kHdrFormat;
    hdr.SwapEffect = FlipEffect(desc->SwapEffect);
    hdr.BufferCount = std::max<UINT>(desc->BufferCount, 2);
    if (hdr.Scaling == DXGI_SCALING_ASPECT_RATIO_STRETCH) hdr.Scaling = DXGI_SCALING_STRETCH;   // Flip model: stretch or none.
    ++t_depth;
    HRESULT hr = g_createForHwnd(factory, device, window, &hdr, fullscreen, restrict, out);
    --t_depth;
    if (FAILED(hr) || !*out) hr = g_createForHwnd(factory, device, window, desc, fullscreen, restrict, out);
    else Convert(*out, target, desc->Format, desc->SwapEffect, desc->BufferCount, desc->BufferUsage);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateForCoreWindow(IDXGIFactory2* factory, IUnknown* device, IUnknown* window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                                  IDXGIOutput* restrict, IDXGISwapChain1** out) {
    Target target;
    if (!desc || !out || DriverCalled(_ReturnAddress()) || !ShouldConvert(device, {desc->Format, desc->SampleDesc.Count, desc->Stereo, desc->Flags, desc->SwapEffect}, factory, nullptr, target))
        return g_createForCoreWindow(factory, device, window, desc, restrict, out);
    DXGI_SWAP_CHAIN_DESC1 hdr = *desc;
    hdr.Format = kHdrFormat;   // CoreWindow swap chains are always flip model.
    ++t_depth;
    HRESULT hr = g_createForCoreWindow(factory, device, window, &hdr, restrict, out);
    --t_depth;
    if (FAILED(hr) || !*out) hr = g_createForCoreWindow(factory, device, window, desc, restrict, out);
    else Convert(*out, target, desc->Format, desc->SwapEffect, desc->BufferCount, desc->BufferUsage);
    return hr;
}

// ---------------------------------------------------------------------------
// Hooks: the swap chain (two slots).
// ---------------------------------------------------------------------------

template <int N>
HRESULT STDMETHODCALLTYPE HookGetBuffer(IDXGISwapChain* swapChain, UINT index, REFIID riid, void** out) {
    if (Chain* c = t_depth == 0 ? FindConverted(swapChain) : nullptr) {
        if (!out) return E_POINTER;
        IUnknown* standIn = c->StandIn(index);
        if (!standIn) { *out = nullptr; return DXGI_ERROR_INVALID_CALL; }
        return standIn->QueryInterface(riid, out);
    }
    return g_getBuffer[N](swapChain, index, riid, out);
}

template <int N>
HRESULT STDMETHODCALLTYPE HookGetDesc(IDXGISwapChain* swapChain, DXGI_SWAP_CHAIN_DESC* desc) {
    const HRESULT hr = g_getDesc[N](swapChain, desc);
    if (SUCCEEDED(hr) && desc && t_depth == 0) {
        if (Chain* c = FindConverted(swapChain)) {
            desc->BufferDesc.Format = c->typed;
            if (c->upgraded) { desc->SwapEffect = c->gameEffect; desc->BufferCount = c->gameCount; }
        }
    }
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE HookGetDesc1(IDXGISwapChain1* swapChain, DXGI_SWAP_CHAIN_DESC1* desc) {
    const HRESULT hr = g_getDesc1[N](swapChain, desc);
    if (SUCCEEDED(hr) && desc && t_depth == 0) {
        if (Chain* c = FindConverted(swapChain)) {
            desc->Format = c->typed;
            if (c->upgraded) { desc->SwapEffect = c->gameEffect; desc->BufferCount = c->gameCount; }
        }
    }
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE HookCheckColorSpace(IDXGISwapChain3* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace, UINT* support) {
    if (support && colorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 && FindConverted(swapChain)) {
        *support = DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT;
        return S_OK;
    }
    return g_checkColorSpace[N](swapChain, colorSpace, support);
}

// A resize of a converted swap chain: the real buffers stay 16-bit float and the
// stand-ins follow. A game that switches to a format of its own (its own HDR)
// gets its format back. An SDR swap chain made before the hooks went in is
// converted here, if it already is flip model (DXGI can't change that on a resize).
// `call(format, count)` is the original resize with the game's other arguments.
template <class Call>
HRESULT Resize(IDXGISwapChain* swapChain, UINT count, DXGI_FORMAT format, Call call) {
    if (t_depth > 0) return call(format, count);
    Chain* c = Find(swapChain);
    if (c && c->converted) {
        // An upgraded bitblt swap chain needs at least two buffers on the flip model.
        const UINT flipCount = c->upgraded && count == 1 ? 2 : count;
        if (c->upgraded && count) c->gameCount = count;
        DXGI_FORMAT typeless{};
        if (format != DXGI_FORMAT_UNKNOWN && !Typeless8Bit(format, typeless)) {
            if (c->StandInsInUse()) return DXGI_ERROR_INVALID_CALL;
            c->DropStandIns();
            c->converted = false;
            ++t_depth;
            const HRESULT hr = call(format, flipCount);
            --t_depth;
            SetSwapChainColorSpace(swapChain, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);   // The game sets its own next.
            const bool hdr = format == kHdrFormat || format == DXGI_FORMAT_R10G10B10A2_UNORM;
            WriteState(hdr ? core::kSdrHdrNativeHdr : core::kSdrHdrUnsupported, hdr ? core::kSdrHdrReasonNone : core::kSdrHdrReasonFormat);
            return hr;
        }
        if (c->StandInsInUse()) return DXGI_ERROR_INVALID_CALL;
        c->DropStandIns();
        ++t_depth;
        HRESULT hr = call(kHdrFormat, flipCount);
        --t_depth;
        if (SUCCEEDED(hr) && format != DXGI_FORMAT_UNKNOWN) { c->typed = format; c->typeless = typeless; }
        if (!c->MakeStandIns()) {
            // Back to the game's own format: the game keeps working, in SDR.
            c->converted = false;
            c->DropStandIns();
            ++t_depth;
            hr = call(Plain(c->typed), 0);
            --t_depth;
            SetSwapChainColorSpace(swapChain, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
            WriteState(core::kSdrHdrFailed);
        }
        return hr;
    }
    // Not converted (yet): made before the hooks went in, or the game had
    // switched back from a format of its own.
    if (!Wanted()) return call(format, count);
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(RealDesc(swapChain, &desc))) return call(format, count);
    if (!IsFlip(desc.SwapEffect)) {   // A bitblt swap chain can only become HDR when the game makes it again.
        WriteState(core::kSdrHdrWaiting);
        return call(format, count);
    }
    const DXGI_FORMAT gameFormat = format != DXGI_FORMAT_UNKNOWN ? format : desc.BufferDesc.Format;
    IUnknown* device = nullptr;
    IDXGIFactory* factory = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&device))) || !device) {
        device = nullptr;
        swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device));
    }
    swapChain->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory));
    Target target;
    const bool convert = ShouldConvert(device, {gameFormat, desc.SampleDesc.Count, FALSE, desc.Flags, desc.SwapEffect}, factory, desc.OutputWindow, target);
    SafeRelease(device);
    SafeRelease(factory);
    if (!convert) return call(format, count);
    if (HasPrivateInterface(swapChain, kPhosphorKey)) {   // 1.58: never on top of Phosphor's HDR.
        WriteState(core::kSdrHdrBlocked, core::kSdrHdrReasonPhosphor);
        return call(format, count);
    }
    if (c) swapChain->SetPrivateDataInterface(kChainKey, nullptr);   // The game had switched away and comes back to SDR: its old state goes.
    ++t_depth;
    HRESULT hr = call(kHdrFormat, count);
    --t_depth;
    if (FAILED(hr)) hr = call(format, count);
    else Convert(swapChain, target, gameFormat, desc.SwapEffect, count ? count : desc.BufferCount, desc.BufferUsage);
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE HookResizeBuffers(IDXGISwapChain* swapChain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    return Resize(swapChain, count, format, [&](DXGI_FORMAT f, UINT n) { return g_resizeBuffers[N](swapChain, n, width, height, f, flags); });
}

template <int N>
HRESULT STDMETHODCALLTYPE HookResizeBuffers1(IDXGISwapChain3* swapChain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags,
                                             const UINT* nodeMasks, IUnknown* const* queues) {
    return Resize(swapChain, count, format, [&](DXGI_FORMAT f, UINT n) { return g_resizeBuffers1[N](swapChain, n, width, height, f, flags, nodeMasks, queues); });
}

// ---------------------------------------------------------------------------
// Hooks: views of a stand-in made without a description take the game's
// format (the stand-in itself is typeless).
// ---------------------------------------------------------------------------

void STDMETHODCALLTYPE HookD3D12CreateRtv(ID3D12Device* device, ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D12_RENDER_TARGET_VIEW_DESC typed{};
            typed.Format = format;
            typed.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            g_d3d12CreateRtv(device, resource, &typed, handle);
            return;
        }
    }
    g_d3d12CreateRtv(device, resource, desc, handle);
}

void STDMETHODCALLTYPE HookD3D12CreateSrv(ID3D12Device* device, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D12_SHADER_RESOURCE_VIEW_DESC typed{};
            typed.Format = format;
            typed.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            typed.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            typed.Texture2D.MipLevels = 1;
            g_d3d12CreateSrv(device, resource, &typed, handle);
            return;
        }
    }
    g_d3d12CreateSrv(device, resource, desc, handle);
}

HRESULT STDMETHODCALLTYPE HookD3D11CreateRtv(ID3D11Device* device, ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC* desc, ID3D11RenderTargetView** out) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D11_RENDER_TARGET_VIEW_DESC typed{};
            typed.Format = format;
            typed.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            return g_d3d11CreateRtv(device, resource, &typed, out);
        }
    }
    return g_d3d11CreateRtv(device, resource, desc, out);
}

HRESULT STDMETHODCALLTYPE HookD3D11CreateSrv(ID3D11Device* device, ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D11_SHADER_RESOURCE_VIEW_DESC typed{};
            typed.Format = format;
            typed.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            typed.Texture2D.MipLevels = 1;
            return g_d3d11CreateSrv(device, resource, &typed, out);
        }
    }
    return g_d3d11CreateSrv(device, resource, desc, out);
}

HRESULT STDMETHODCALLTYPE HookD3D10CreateRtv(ID3D10Device* device, ID3D10Resource* resource, const D3D10_RENDER_TARGET_VIEW_DESC* desc, ID3D10RenderTargetView** out) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D10_RENDER_TARGET_VIEW_DESC typed{};
            typed.Format = format;
            typed.ViewDimension = D3D10_RTV_DIMENSION_TEXTURE2D;
            return g_d3d10CreateRtv(device, resource, &typed, out);
        }
    }
    return g_d3d10CreateRtv(device, resource, desc, out);
}

HRESULT STDMETHODCALLTYPE HookD3D10CreateSrv(ID3D10Device* device, ID3D10Resource* resource, const D3D10_SHADER_RESOURCE_VIEW_DESC* desc, ID3D10ShaderResourceView** out) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D10_SHADER_RESOURCE_VIEW_DESC typed{};
            typed.Format = format;
            typed.ViewDimension = D3D10_SRV_DIMENSION_TEXTURE2D;
            typed.Texture2D.MipLevels = 1;
            return g_d3d10CreateSrv(device, resource, &typed, out);
        }
    }
    return g_d3d10CreateSrv(device, resource, desc, out);
}

HRESULT STDMETHODCALLTYPE HookD3D10CreateSrv1(ID3D10Device1* device, ID3D10Resource* resource, const D3D10_SHADER_RESOURCE_VIEW_DESC1* desc, ID3D10ShaderResourceView1** out) {
    if (!desc && resource) {
        if (const DXGI_FORMAT format = StandInFormat(resource); format != DXGI_FORMAT_UNKNOWN) {
            D3D10_SHADER_RESOURCE_VIEW_DESC1 typed{};
            typed.Format = format;
            typed.ViewDimension = D3D10_1_SRV_DIMENSION_TEXTURE2D;
            typed.Texture2D.MipLevels = 1;
            return g_d3d10CreateSrv1(device, resource, &typed, out);
        }
    }
    return g_d3d10CreateSrv1(device, resource, desc, out);
}

#define FLATLINE_SLOTS(name) {reinterpret_cast<void*>(&name<0>), reinterpret_cast<void*>(&name<1>)}
void* const kGetBufferDetours[kSlots] FLATLINE_SLOTS(HookGetBuffer);
void* const kGetDescDetours[kSlots] FLATLINE_SLOTS(HookGetDesc);
void* const kResizeBuffersDetours[kSlots] FLATLINE_SLOTS(HookResizeBuffers);
void* const kGetDesc1Detours[kSlots] FLATLINE_SLOTS(HookGetDesc1);
void* const kCheckColorSpaceDetours[kSlots] FLATLINE_SLOTS(HookCheckColorSpace);
void* const kResizeBuffers1Detours[kSlots] FLATLINE_SLOTS(HookResizeBuffers1);
#undef FLATLINE_SLOTS

// Hooks `target` in the first free slot (or nothing, when a slot has it already).
bool HookSlot(AddHookFn addHook, void* target, void* const* detours, void** targets, void** originals) {
    if (!target) return false;
    for (int i = 0; i < kSlots; ++i) if (targets[i] == target) return true;
    for (int i = 0; i < kSlots; ++i) {
        if (targets[i]) continue;
        if (!addHook(target, detours[i], &originals[i])) return false;
        targets[i] = target;
        return true;
    }
    return false;
}

// The swap chain functions of `swapChain`'s class.
bool HookSwapChain(AddHookFn addHook, IDXGISwapChain1* swapChain) {
    IDXGISwapChain3* swapChain3 = nullptr;
    swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swapChain3));
    void** sc = VTable(swapChain);
    const bool ok = HookSlot(addHook, sc[9], kGetBufferDetours, g_getBufferTarget, reinterpret_cast<void**>(g_getBuffer)) &&
                    HookSlot(addHook, sc[12], kGetDescDetours, g_getDescTarget, reinterpret_cast<void**>(g_getDesc)) &&
                    HookSlot(addHook, sc[13], kResizeBuffersDetours, g_resizeBuffersTarget, reinterpret_cast<void**>(g_resizeBuffers)) &&
                    HookSlot(addHook, sc[18], kGetDesc1Detours, g_getDesc1Target, reinterpret_cast<void**>(g_getDesc1)) &&
                    swapChain3 &&
                    HookSlot(addHook, VTable(swapChain3)[37], kCheckColorSpaceDetours, g_checkColorSpaceTarget, reinterpret_cast<void**>(g_checkColorSpace)) &&
                    HookSlot(addHook, VTable(swapChain3)[39], kResizeBuffers1Detours, g_resizeBuffers1Target, reinterpret_cast<void**>(g_resizeBuffers1));
    if (swapChain3) swapChain3->Release();
    return ok;
}

bool HookFactory(AddHookFn addHook, IDXGIFactory2* factory) {
    if (g_factoryHooked) return true;
    void** f = VTable(factory);
    g_factoryHooked = addHook(f[10], reinterpret_cast<void*>(&HookCreateSwapChain), reinterpret_cast<void**>(&g_createSwapChain)) &&
                      addHook(f[15], reinterpret_cast<void*>(&HookCreateForHwnd), reinterpret_cast<void**>(&g_createForHwnd)) &&
                      addHook(f[16], reinterpret_cast<void*>(&HookCreateForCoreWindow), reinterpret_cast<void**>(&g_createForCoreWindow));
    return g_factoryHooked;
}

HWND ProbeWindow() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FlatlineSdrHdrProbe";
    RegisterClassExW(&wc);
    return CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
}

DXGI_SWAP_CHAIN_DESC1 ProbeDesc() {
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 64;
    desc.Height = 64;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    return desc;
}

using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);

// Direct3D 12's functions, through a throwaway device and swap chain.
bool InstallD3D12(AddHookFn addHook, CreateFactoryFn createFactory, HWND window) {
    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    using CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    auto createDevice = d3d12 ? reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
    if (!createDevice) return false;
    ID3D12Device* device{};
    ID3D12CommandQueue* queue{};
    IDXGIFactory2* factory{};
    IDXGISwapChain1* swapChain{};
    bool ok = false;
    if (SUCCEEDED(createDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&device))) && device) {
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        const DXGI_SWAP_CHAIN_DESC1 desc = ProbeDesc();
        if (SUCCEEDED(device->CreateCommandQueue(&queueDesc, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) && queue &&
            SUCCEEDED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory))) && factory &&
            SUCCEEDED(factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &swapChain)) && swapChain) {
            void** d = VTable(device);
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
            D3D12_RESOURCE_DESC tiny{};
            tiny.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            tiny.Width = 256; tiny.Height = 1; tiny.DepthOrArraySize = 1; tiny.MipLevels = 1;
            tiny.SampleDesc.Count = 1; tiny.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ID3D12Resource* resource{};
            ok = SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &tiny, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                           __uuidof(ID3D12Resource), reinterpret_cast<void**>(&resource))) && resource &&
                 HookDescriptions(addHook, resource, kD3D12GetDesc, reinterpret_cast<void*>(&HookD3D12GetDesc), reinterpret_cast<void**>(&g_d3d12GetDesc),
                                  kIidD3D12Resource2, kD3D12GetDesc1, reinterpret_cast<void*>(&HookD3D12GetDesc1), reinterpret_cast<void**>(&g_d3d12GetDesc1)) &&
                 HookSwapChain(addHook, swapChain) &&
                 addHook(d[18], reinterpret_cast<void*>(&HookD3D12CreateSrv), reinterpret_cast<void**>(&g_d3d12CreateSrv)) &&
                 addHook(d[20], reinterpret_cast<void*>(&HookD3D12CreateRtv), reinterpret_cast<void**>(&g_d3d12CreateRtv)) &&
                 HookFactory(addHook, factory);
            SafeRelease(resource);
        }
    }
    if (swapChain) swapChain->Release();
    if (factory) factory->Release();
    if (queue) queue->Release();
    if (device) device->Release();
    return ok;
}

// Direct3D 11's functions, likewise.
bool InstallD3D11(AddHookFn addHook, CreateFactoryFn createFactory, HWND window) {
    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    auto createDevice = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(d3d11, "D3D11CreateDevice")) : nullptr;
    if (!createDevice) return false;
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    IDXGIFactory2* factory{};
    IDXGISwapChain1* swapChain{};
    bool ok = false;
    HRESULT hr = createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) hr = createDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (SUCCEEDED(hr) && device) {
        const DXGI_SWAP_CHAIN_DESC1 desc = ProbeDesc();
        if (SUCCEEDED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory))) && factory &&
            SUCCEEDED(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &swapChain)) && swapChain) {
            void** d = VTable(device);
            D3D11_TEXTURE2D_DESC tiny{};
            tiny.Width = 4; tiny.Height = 4; tiny.MipLevels = 1; tiny.ArraySize = 1;
            tiny.Format = DXGI_FORMAT_R8G8B8A8_UNORM; tiny.SampleDesc.Count = 1; tiny.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* texture{};
            ok = SUCCEEDED(device->CreateTexture2D(&tiny, nullptr, &texture)) && texture &&
                 HookDescriptions(addHook, texture, kD3D11GetDesc, reinterpret_cast<void*>(&HookD3D11GetDesc), reinterpret_cast<void**>(&g_d3d11GetDesc),
                                  kIidTexture2D1, kD3D11GetDesc1, reinterpret_cast<void*>(&HookD3D11GetDesc1), reinterpret_cast<void**>(&g_d3d11GetDesc1)) &&
                 HookSwapChain(addHook, swapChain) &&
                 addHook(d[7], reinterpret_cast<void*>(&HookD3D11CreateSrv), reinterpret_cast<void**>(&g_d3d11CreateSrv)) &&
                 addHook(d[9], reinterpret_cast<void*>(&HookD3D11CreateRtv), reinterpret_cast<void**>(&g_d3d11CreateRtv)) &&
                 HookFactory(addHook, factory);
            SafeRelease(texture);
        }
    }
    if (swapChain) swapChain->Release();
    if (factory) factory->Release();
    if (context) context->Release();
    if (device) device->Release();
    return ok;
}

// Direct3D 10's functions, likewise.
bool InstallD3D10(AddHookFn addHook, CreateFactoryFn createFactory, HWND window) {
    ID3D10Device* device{};
    for (const D3D10_DRIVER_TYPE type : {D3D10_DRIVER_TYPE_HARDWARE, D3D10_DRIVER_TYPE_WARP}) {
        if (device) break;
        if (const HMODULE d3d10 = GetModuleHandleW(L"d3d10.dll")) {
            const auto create = reinterpret_cast<decltype(&D3D10CreateDevice)>(reinterpret_cast<void*>(GetProcAddress(d3d10, "D3D10CreateDevice")));
            if (!create || FAILED(create(nullptr, type, nullptr, 0, D3D10_SDK_VERSION, &device))) device = nullptr;
        } else if (const HMODULE d3d101 = GetModuleHandleW(L"d3d10_1.dll")) {
            const auto create = reinterpret_cast<decltype(&D3D10CreateDevice1)>(reinterpret_cast<void*>(GetProcAddress(d3d101, "D3D10CreateDevice1")));
            ID3D10Device1* device1{};
            if (create && SUCCEEDED(create(nullptr, type, nullptr, 0, D3D10_FEATURE_LEVEL_10_0, D3D10_1_SDK_VERSION, &device1))) device = device1;
        }
    }
    if (!device) return false;
    IDXGIFactory2* factory{};
    IDXGISwapChain1* swapChain{};
    ID3D10Texture2D* texture{};
    ID3D10Device1* device1{};
    const DXGI_SWAP_CHAIN_DESC1 desc = ProbeDesc();
    D3D10_TEXTURE2D_DESC tiny{};
    tiny.Width = 4; tiny.Height = 4; tiny.MipLevels = 1; tiny.ArraySize = 1;
    tiny.Format = DXGI_FORMAT_R8G8B8A8_UNORM; tiny.SampleDesc.Count = 1; tiny.BindFlags = D3D10_BIND_SHADER_RESOURCE;
    void** d = VTable(device);
    const bool ok = SUCCEEDED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory))) && factory &&
                    SUCCEEDED(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &swapChain)) && swapChain &&
                    SUCCEEDED(device->CreateTexture2D(&tiny, nullptr, &texture)) && texture &&
                    HookSwapChain(addHook, swapChain) &&
                    addHook(VTable(texture)[kD3D10GetDesc], reinterpret_cast<void*>(&HookD3D10GetDesc), reinterpret_cast<void**>(&g_d3d10GetDesc)) &&
                    addHook(d[75], reinterpret_cast<void*>(&HookD3D10CreateSrv), reinterpret_cast<void**>(&g_d3d10CreateSrv)) &&
                    addHook(d[76], reinterpret_cast<void*>(&HookD3D10CreateRtv), reinterpret_cast<void**>(&g_d3d10CreateRtv)) &&
                    (FAILED(device->QueryInterface(__uuidof(ID3D10Device1), reinterpret_cast<void**>(&device1))) ||
                     addHook(VTable(device1)[98], reinterpret_cast<void*>(&HookD3D10CreateSrv1), reinterpret_cast<void**>(&g_d3d10CreateSrv1))) &&
                    HookFactory(addHook, factory);
    SafeRelease(device1);
    SafeRelease(texture);
    SafeRelease(swapChain);
    SafeRelease(factory);
    device->Release();
    return ok;
}

// ---------------------------------------------------------------------------
// 2.16: a game can make its device and its only swap chain within half a second, and putting the hooks above in takes
// about as long. So the game's first device waits for them. These hooks go in as Direct3D is loaded, before the game
// can call it. Flatline never loads Direct3D itself for this: that early, it can hang the game.
// ---------------------------------------------------------------------------

bool g_mayHold = false;
std::atomic<bool> g_ready10{false}, g_ready11{false}, g_ready12{false};   // Install's hooks for that API are in, or can't be.
DWORD g_hookThread = 0;                                 // Flatline's own devices never wait.
constexpr ULONGLONG kGateMs = 3000;                     // A game is never held longer than this, all its calls together.
std::atomic<ULONGLONG> g_gateEnds{0};

} // namespace

bool OnHookThread() { return GetCurrentThreadId() == g_hookThread; }

void WaitForHooks(const std::atomic<bool>& ready) {
    if (ready || !Wanted() || OnHookThread() || t_depth > 0) return;   // Flatline's own devices don't need them.
    ULONGLONG ends = 0;
    const ULONGLONG now = GetTickCount64();
    if (g_gateEnds.compare_exchange_strong(ends, now + kGateMs)) ends = now + kGateMs;
    while (!ready && GetTickCount64() < ends) Sleep(2);
}

namespace {

using D3D12CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
PFN_D3D11_CREATE_DEVICE g_d3d11CreateDevice{};
PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN g_d3d11CreateDeviceAndSwapChain{};
D3D12CreateDeviceFn g_d3d12CreateDevice{};
decltype(&D3D10CreateDevice) g_d3d10CreateDevice{};
decltype(&D3D10CreateDeviceAndSwapChain) g_d3d10CreateDeviceAndSwapChain{};
decltype(&D3D10CreateDevice1) g_d3d10CreateDevice1{};
decltype(&D3D10CreateDeviceAndSwapChain1) g_d3d10CreateDeviceAndSwapChain1{};

HRESULT WINAPI HookD3D10CreateDevice(IDXGIAdapter* adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, UINT sdk, ID3D10Device** device) {
    WaitForHooks(g_ready10);
    return g_d3d10CreateDevice(adapter, type, software, flags, sdk, device);
}
HRESULT WINAPI HookD3D10CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, UINT sdk,
                                                 DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D10Device** device) {
    WaitForHooks(g_ready10);
    return g_d3d10CreateDeviceAndSwapChain(adapter, type, software, flags, sdk, desc, swapChain, device);
}
HRESULT WINAPI HookD3D10CreateDevice1(IDXGIAdapter* adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, D3D10_FEATURE_LEVEL1 level, UINT sdk, ID3D10Device1** device) {
    WaitForHooks(g_ready10);
    return g_d3d10CreateDevice1(adapter, type, software, flags, level, sdk, device);
}
HRESULT WINAPI HookD3D10CreateDeviceAndSwapChain1(IDXGIAdapter* adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, D3D10_FEATURE_LEVEL1 level, UINT sdk,
                                                  DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D10Device1** device) {
    WaitForHooks(g_ready10);
    return g_d3d10CreateDeviceAndSwapChain1(adapter, type, software, flags, level, sdk, desc, swapChain, device);
}

HRESULT WINAPI HookD3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count,
                                     UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    WaitForHooks(g_ready11);
    return g_d3d11CreateDevice(adapter, type, software, flags, levels, count, sdk, device, level, context);
}

HRESULT WINAPI HookD3D11CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
                                                 UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** device,
                                                 D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    WaitForHooks(g_ready11);
    return g_d3d11CreateDeviceAndSwapChain(adapter, type, software, flags, levels, count, sdk, desc, swapChain, device, level, context);
}

HRESULT WINAPI HookD3D12CreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** device) {
    WaitForHooks(g_ready12);
    return g_d3d12CreateDevice(adapter, level, riid, device);
}

// What makes a device, by DLL.
struct Gate { const wchar_t* dll; const char* name; void* detour; void** original; const std::atomic<bool>& ready; std::atomic<bool> held{false}; };
template <class Fn> Gate MakeGate(const wchar_t* dll, const char* name, Fn* detour, Fn*& original, const std::atomic<bool>& ready) {
    return {dll, name, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original), ready};
}
Gate g_gates[]{
    MakeGate(L"d3d10.dll", "D3D10CreateDevice", &HookD3D10CreateDevice, g_d3d10CreateDevice, g_ready10),
    MakeGate(L"d3d10.dll", "D3D10CreateDeviceAndSwapChain", &HookD3D10CreateDeviceAndSwapChain, g_d3d10CreateDeviceAndSwapChain, g_ready10),
    MakeGate(L"d3d10_1.dll", "D3D10CreateDevice1", &HookD3D10CreateDevice1, g_d3d10CreateDevice1, g_ready10),
    MakeGate(L"d3d10_1.dll", "D3D10CreateDeviceAndSwapChain1", &HookD3D10CreateDeviceAndSwapChain1, g_d3d10CreateDeviceAndSwapChain1, g_ready10),
    MakeGate(L"d3d11.dll", "D3D11CreateDevice", &HookD3D11CreateDevice, g_d3d11CreateDevice, g_ready11),
    MakeGate(L"d3d11.dll", "D3D11CreateDeviceAndSwapChain", &HookD3D11CreateDeviceAndSwapChain, g_d3d11CreateDeviceAndSwapChain, g_ready11),
    MakeGate(L"d3d12.dll", "D3D12CreateDevice", &HookD3D12CreateDevice, g_d3d12CreateDevice, g_ready12),
};

} // namespace

void Init(core::PacerBlock* block) {
    g_block = block;
    g_hookThread = GetCurrentThreadId();
}

void AllowHold() { g_mayHold = g_atStart = true; }

void HoldGame(AddHookFn hookNow, const wchar_t* dll, HMODULE module) {
    if (!g_mayHold || !Wanted()) return;
    for (Gate& g : g_gates)
        if (_wcsicmp(g.dll, dll) == 0 && !g.ready && !g.held.exchange(true)) hookNow(reinterpret_cast<void*>(GetProcAddress(module, g.name)), g.detour, g.original);
}

void LetGameGo() {
    g_ready10 = g_d3d10Tried || g_wrapped;
    g_ready11 = g_d3d11Tried || g_wrapped;
    g_ready12 = g_d3d12Tried || g_wrapped;
}

bool Wanted() {
    const core::PacerBlock* b = g_block;
    return b && b->sdrHdrOn != 0;
}

namespace {
bool Want10() { return g_atStart && !g_d3d10Tried && (GetModuleHandleW(L"d3d10.dll") || GetModuleHandleW(L"d3d10_1.dll")); }
} // namespace

bool Installed() {
    if (g_wrapped) return true;
    if (!GetModuleHandleW(L"dxgi.dll")) return true;   // Nothing to hook yet.
    return (g_d3d12Tried || !GetModuleHandleW(L"d3d12.dll")) && (g_d3d11Tried || !GetModuleHandleW(L"d3d11.dll")) && !Want10();
}

bool Install(AddHookFn addHook) {
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    if (!createFactory) return false;
    const bool want12 = !g_d3d12Tried && GetModuleHandleW(L"d3d12.dll");
    const bool want11 = !g_d3d11Tried && GetModuleHandleW(L"d3d11.dll");
    const bool want10 = Want10();
    if (!want12 && !want11 && !want10) return false;
    if (g_block && g_block->dxgiJoin != core::kDxgiJoinProbe) {   // Decided as DXGI was hooked (pacer_dll.cpp, HookGraphics).
        g_wrapped = true;
        WriteState(core::kSdrHdrBlocked, core::kSdrHdrReasonWrapper);
        return false;
    }
    HWND window = ProbeWindow();
    if (!window) return false;
    bool added = false;
    ++t_depth;   // The probe swap chains are never converted.
    if (want12) { g_d3d12Tried = true; g_d3d12Hooked = InstallD3D12(addHook, createFactory, window); added = added || g_d3d12Hooked; }
    if (want11) { g_d3d11Tried = true; g_d3d11Hooked = InstallD3D11(addHook, createFactory, window); added = added || g_d3d11Hooked; }
    if (want10) { g_d3d10Tried = true; g_d3d10Hooked = InstallD3D10(addHook, createFactory, window); added = added || g_d3d10Hooked; }
    --t_depth;
    DestroyWindow(window);
    if (!g_d3d12Hooked && !g_d3d11Hooked && !g_d3d10Hooked) WriteState(core::kSdrHdrFailed);
    return added;
}

void BeforePresent(IDXGISwapChain* swapChain, void* caller) {
    if (DriverCalled(caller)) return;
    if (!g_d3d12Hooked && !g_d3d11Hooked && !g_d3d10Hooked) {
        if (g_wrapped && Wanted()) WriteState(core::kSdrHdrBlocked, core::kSdrHdrReasonWrapper);
        else if (g_block && g_block->sdrHdrState != core::kSdrHdrOff && !Wanted()) WriteState(core::kSdrHdrOff);
        return;
    }
    if (Chain* c = FindConverted(swapChain)) {
        c->Draw();
        WriteState(!Wanted() ? core::kSdrHdrOff : DisplayInHdr() ? core::kSdrHdrRunning : core::kSdrHdrDisplaySdr);
        return;
    }
    if (!Wanted()) { WriteState(core::kSdrHdrOff); return; }
    // Not converted: Direct3D 10 in a game that already ran says so; others wait for a new or resized swap
    // chain (unless the creation already said why).
    static void* s_checked = nullptr;
    static bool s_supported = false;
    if (s_checked != swapChain) {
        s_checked = swapChain;
        IUnknown* device = nullptr;
        // 2.19: a Direct3D 12 swap chain gives out its device, not its queue: DirectX 12 games that ran already were told
        // that SDR to HDR doesn't work in them.
        s_supported = (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&device))) && device) ||
                      (device = Direct3D11Device(swapChain)) != nullptr ||
                      (g_atStart && SUCCEEDED(swapChain->GetDevice(kIidD3D10Device, reinterpret_cast<void**>(&device))) && device);
        SafeRelease(device);
    }
    if (!s_supported) { WriteState(core::kSdrHdrUnsupported, core::kSdrHdrReasonApi); return; }
    if (g_block && (g_block->sdrHdrState == core::kSdrHdrOff || g_block->sdrHdrState == core::kSdrHdrRunning ||
                    (g_block->sdrHdrState == core::kSdrHdrUnsupported && g_block->sdrHdrReason == core::kSdrHdrReasonApi)))
        WriteState(core::kSdrHdrWaiting);
}

OwnCalls::OwnCalls() { ++t_depth; }
OwnCalls::~OwnCalls() { --t_depth; }

HRESULT GetRealBuffer(IDXGISwapChain* swapChain, UINT index, REFIID riid, void** out) { return RealGetBuffer(swapChain, index, riid, out); }

HRESULT GetRealDesc(IDXGISwapChain* swapChain, DXGI_SWAP_CHAIN_DESC* desc) { return RealDesc(swapChain, desc); }

int32_t MadeBy(IDXGISwapChain* swapChain) {
    if (FindConverted(swapChain)) return static_cast<int32_t>(core::HdrMadeBy::Flatline);
    if (HasPrivateInterface(swapChain, kPhosphorKey)) return static_cast<int32_t>(core::HdrMadeBy::Phosphor);
    return static_cast<int32_t>(core::HdrMadeBy::Game);
}

bool FilterSetColorSpace(IDXGISwapChain* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace, HRESULT& result) {
    if (t_own || !FindConverted(swapChain)) return false;
    (void)colorSpace;   // The swap chain stays scRGB, whatever the game asks for.
    result = S_OK;
    return true;
}

} // namespace flatline::sdrhdr
