// FlatlinePacer.dll: motion clarity for Direct3D 9 (see motion_d3d9.h).

#include "pacer/motion_d3d9.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#include "core/motion.h"
#include "pacer/gpu_fence.h"
#include "pacer/motion_loop.h"

namespace flatline::motion::d3d9 {
namespace {

namespace core = spikebuster::core;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// The shader of motion_shader.h for shader model 3: the same math (Blur
// Busters' CRT beam simulator formula, MIT; see motion_shader.h), with the
// parameters in c0 to c2 and the size in c3.
constexpr const char kShader[] = R"HLSL(
float4 P0 : register(c0);   // ratio, windowStart, gain, gamma
float4 P1 : register(c1);   // encoding, peakScale, splitX, scan (core::MotionShaderScan)
float4 P2 : register(c2);   // srgbView, boost, hold, phase (1.34)
float4 Size : register(c3); // width, height, 1/width, 1/height
sampler2D frame0 : register(s0);
sampler2D frame1 : register(s1);
sampler2D frame2 : register(s2);

float4 VS(float4 pos : POSITION) : POSITION { return pos; }

float3 Decode(float3 v) {
    return pow(saturate(v), P0.w);
}

float3 Encode(float3 n) {
    return pow(saturate(n), 1.0 / P0.w);
}

float3 Overlap(float3 start, float3 end, float a, float b) {
    return max(float3(0, 0, 0), min(end, b.xxx) - max(start, a.xxx));
}

// 1.52 sharper rolling scan: Timothy Lottes' anti scan-and-hold row timing
// (RBF/BF2, (c) 2024 Timothy Lottes & Mark Rejhon, MIT, third_party/lottes-rbf).
// `sharp` 1 moves each row's start quickly past the middle of a refresh.
float Sharpen(float s, float sharp) {
    float q = frac(s);
    float q2 = q * q, r = 1.0 - q, r2 = r * r;
    float q8 = q2 * q2 * q2 * q2, r8 = r2 * r2 * r2 * r2;
    return floor(s) + lerp(q, q8 / (q8 + r8), sharp);
}

// One frame's light in this refresh from `start` on (1.49: `keep` 1 keeps the
// colors together, core::BeamLightRgb), as a blend so there are no branches.
float3 Spread(float3 L, float start, float a, float b, float keep) {
    float3 own = Overlap(start.xxx, start + L, a, b);
    float m = max(L.r, max(L.g, L.b));
    float share = max(0.0, min(start + m, b) - max(start, a)) / max(m, 1e-6);
    return lerp(own, L * share, keep);
}

float4 PS(float2 vpos : VPOS) : COLOR {
    // Written without branches or comparisons (saturate and lerp instead):
    // simple for every shader model 3 compiler and GPU.
    float2 pixel = floor(vpos) + 0.5;
    float4 uv = float4(pixel * Size.zw, 0, 0);
    float ratio = P0.x, a = P0.y, gain = P0.z;
    float3 c0 = tex2Dlod(frame0, uv).rgb;
    float k = ratio * gain;
    float rolling = saturate((frac(P1.w * 0.5 + 0.01) * 2.0 - 0.5) * 8.0);   // 1 for scan 1 and 3.
    float keep = saturate((frac(P1.w * 0.25 + 0.01) * 4.0 - 1.5) * 8.0);   // 1 for scan 2, 3 and 7.
    float sharp = saturate((P1.w - 3.5) * 8.0);   // 1.52: 1 for scan 7.
    float s = rolling * pixel.y * Size.w * ratio;
    float b = a + 1.0;
    float o = frac(a);   // 1.52: the refresh grid's offset from this frame's start (fractional ratios).
    float3 L0 = Decode(c0) * P2.y * k;
    float3 L1 = Decode(tex2Dlod(frame1, uv).rgb) * k;
    float3 L2 = Decode(tex2Dlod(frame2, uv).rgb) * k;
    float3 light = Spread(L0, Sharpen(s - o, sharp) + o + P2.w, a, b, keep) + Spread(L1, Sharpen(s - ratio - o, sharp) + o + P2.w, a, b, keep)
                 + Spread(L2, Sharpen(s - 2.0 * ratio - o, sharp) + o + P2.w, a, b, keep);
    // windowStart is a whole number: 1 from the second refresh on.
    light = max(light, Decode(c0) * P2.z * saturate((a - 0.5) * 8.0));
    // Comparison half (x < splitX, a whole number; pixel centers are at .5):
    // the game as it is, at the same average brightness.
    light = lerp(light, Decode(c0) * gain, saturate((P1.z - pixel.x) * 8.0));
    return float4(Encode(light), 1);
}
)HLSL";

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
CompileFn Compiler() {
    static CompileFn compile = [] {
        HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
        return module ? reinterpret_cast<CompileFn>(GetProcAddress(module, "D3DCompile")) : nullptr;
    }();
    return compile;
}

HRESULT Compile(const char* entry, const char* target, ID3DBlob** blob) {
    auto compile = Compiler();
    if (!compile) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kShader, sizeof(kShader) - 1, "flatline-motion-d3d9", nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
    SafeRelease(errors);
    return hr;
}

bool FormatOk(D3DFORMAT format) {
    switch (format) {
    case D3DFMT_X8R8G8B8: case D3DFMT_A8R8G8B8: case D3DFMT_A2R10G10B10: case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5:
        return true;
    default:
        return false;
    }
}

// The device's reference count, without changing it.
ULONG RefCount(IUnknown* object) {
    object->AddRef();
    return object->Release();
}

// ---------------------------------------------------------------------------
// The engine: a motion Target on one Direct3D 9 device's swap chain 0.
// ---------------------------------------------------------------------------

class Engine final : public Target {
public:
    explicit Engine(IDirect3DDevice9* device) : device_(device) {}
    ~Engine() override { Destroy(); }

    bool Init() {
        api = core::kMotionApiD3D9;
        IDirect3DSwapChain9* swapChain = nullptr;
        HRESULT hr = device_->GetSwapChain(0, &swapChain);
        if (FAILED(hr) || !swapChain) return Fail(hr);
        D3DPRESENT_PARAMETERS pp{};
        hr = swapChain->GetPresentParameters(&pp);
        swapChain->Release();
        if (FAILED(hr)) return Fail(hr);
        format = static_cast<uint32_t>(pp.BackBufferFormat);
        width = pp.BackBufferWidth;
        height = pp.BackBufferHeight;
        multisampled_ = pp.MultiSampleType != D3DMULTISAMPLE_NONE;
        window = pp.hDeviceWindow;
        if (!window) {
            D3DDEVICE_CREATION_PARAMETERS creation{};
            if (SUCCEEDED(device_->GetCreationParameters(&creation))) window = creation.hFocusWindow;
        }
        // Each present must wait for its own refresh.
        if (pp.PresentationInterval != D3DPRESENT_INTERVAL_ONE && pp.PresentationInterval != D3DPRESENT_INTERVAL_DEFAULT)
            return Unsupported(core::kMotionErrorNoVsync);
        if (!FormatOk(pp.BackBufferFormat)) return Unsupported(core::kMotionErrorFormat);
        const ULONG before = RefCount(device_);
        canDraw_ = InitDraw(pp.BackBufferFormat);
        if (!canDraw_) ReleaseDraw();
        ownRefs_ = RefCount(device_) - before;
        return true;
    }

    // Our objects' references on the device (see the Release hook).
    ULONG OwnRefs() const { return ownRefs_; }
    IDirect3DDevice9* Device() const { return device_; }

    void SetCall(const PresentCall& call) { call_ = call; }
    HRESULT result = S_OK;

    bool CanDraw() override {
        if (!canDraw_ && !error) { error = drawError_; errorUnsupported = true; }
        return canDraw_;
    }

    bool Begin(int index) override {
        (void)index;
        SafeRelease(backBuffer_);
        const HRESULT hr = device_->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer_);
        if (FAILED(hr) || !backBuffer_) { error = hr; errorUnsupported = false; return false; }
        return true;
    }

    void CopyFrame(int slot) override {
        if (canDraw_) device_->StretchRect(backBuffer_, nullptr, ringSurface_[slot], nullptr, D3DTEXF_NONE);
    }

    void Draw(const Params& params, const int slots[3]) override {
        if (!canDraw_) return;
        // Save what this draw changes; state blocks hold everything but the targets.
        state_->Capture();
        IDirect3DSurface9* targets[4]{};
        for (DWORD i = 0; i < renderTargets_; ++i) device_->GetRenderTarget(i, &targets[i]);
        IDirect3DSurface9* depth = nullptr;
        device_->GetDepthStencilSurface(&depth);
        IDirect3DVertexBuffer9* stream = nullptr;
        UINT streamOffset = 0, streamStride = 0, streamFreq = 1;
        device_->GetStreamSource(0, &stream, &streamOffset, &streamStride);
        device_->GetStreamSourceFreq(0, &streamFreq);

        device_->SetRenderTarget(0, backBuffer_);   // Also sets the viewport to the whole buffer.
        for (DWORD i = 1; i < renderTargets_; ++i) device_->SetRenderTarget(i, nullptr);
        device_->SetDepthStencilSurface(nullptr);
        const DWORD states[][2]{
            {D3DRS_ZENABLE, D3DZB_FALSE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE},
            {D3DRS_STENCILENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0xF},
            {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0},
            {D3DRS_MULTISAMPLEANTIALIAS, FALSE}, {D3DRS_TWOSIDEDSTENCILMODE, FALSE}};
        for (const auto& s : states) device_->SetRenderState(static_cast<D3DRENDERSTATETYPE>(s[0]), s[1]);
        for (DWORD i = 0; i < 3; ++i) {
            device_->SetTexture(i, ring_[slots[i]]);
            device_->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            device_->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            device_->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            device_->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            device_->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            device_->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
            device_->SetSamplerState(i, D3DSAMP_MAXMIPLEVEL, 0);
        }
        device_->SetVertexDeclaration(declaration_);
        device_->SetVertexShader(vertexShader_);
        device_->SetPixelShader(pixelShader_);
        const float constants[16]{params.ratio, params.windowStart, params.gain, params.gamma,
                                  params.encoding, params.peakScale, params.splitX, params.scan,
                                  params.srgbView, params.boost, params.hold, params.phase,
                                  static_cast<float>(width), static_cast<float>(height), 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
        device_->SetPixelShaderConstantF(0, constants, 4);
        device_->SetStreamSource(0, vertices_, 0, sizeof(float) * 4);
        device_->SetStreamSourceFreq(0, 1);
        if (SUCCEEDED(device_->BeginScene())) {
            device_->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
            device_->EndScene();
        }

        // Put the game's state back: targets first (setting one resets the
        // viewport), then the state block (the game's viewport among the rest).
        for (DWORD i = 0; i < renderTargets_; ++i) {
            if (i == 0 && !targets[0]) continue;   // Render target 0 can't be empty.
            device_->SetRenderTarget(i, targets[i]);
            SafeRelease(targets[i]);
        }
        device_->SetDepthStencilSurface(depth);
        SafeRelease(depth);
        device_->SetStreamSource(0, stream, streamOffset, streamStride);
        device_->SetStreamSourceFreq(0, streamFreq);
        SafeRelease(stream);
        state_->Apply();
    }

    void Clear() override { device_->ColorFill(backBuffer_, nullptr, D3DCOLOR_ARGB(255, 0, 0, 0)); }

    void CaptureRefresh(const wchar_t* path) override {
        if (multisampled_ || !path) return;
        D3DSURFACE_DESC desc{};
        backBuffer_->GetDesc(&desc);
        if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8) return;
        if (!readback_ && FAILED(device_->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &readback_, nullptr))) return;
        if (FAILED(device_->GetRenderTargetData(backBuffer_, readback_))) return;
        D3DLOCKED_RECT locked{};
        if (FAILED(readback_->LockRect(&locked, nullptr, D3DLOCK_READONLY))) return;
        WriteBmp(path, static_cast<const uint8_t*>(locked.pBits), static_cast<uint32_t>(locked.Pitch), desc.Width, desc.Height, true);
        readback_->UnlockRect();
    }

    bool Present(int index) override {
        SafeRelease(backBuffer_);
        result = Call(index == 0);
        if (index == 0 && FAILED(result)) error = result;
        return SUCCEEDED(result);
    }

    void EndFrame() override { SafeRelease(backBuffer_); }

    void PassThrough() override { result = Call(true); }

private:
    bool Fail(HRESULT hr) { error = hr; errorUnsupported = false; return false; }
    bool Unsupported(int32_t code) { error = code; errorUnsupported = true; return false; }

    // The game's present, or an added refresh (no dirty region, no flags).
    HRESULT Call(bool game) {
        const RGNDATA* dirty = game ? call_.dirty : nullptr;
        const DWORD flags = game ? call_.flags : 0;
        if (call_.swapPresent) return call_.swapPresent(call_.swapChain, call_.source, call_.dest, call_.window, dirty, flags);
        if (call_.presentEx) return call_.presentEx(static_cast<IDirect3DDevice9Ex*>(call_.device), call_.source, call_.dest, call_.window, dirty, flags);
        return call_.present(call_.device, call_.source, call_.dest, call_.window, dirty);
    }

    bool InitDraw(D3DFORMAT backBufferFormat) {
        D3DCAPS9 caps{};
        device_->GetDeviceCaps(&caps);
        drawError_ = core::kMotionErrorFormat;
        if (caps.PixelShaderVersion < D3DPS_VERSION(3, 0) || caps.VertexShaderVersion < D3DVS_VERSION(3, 0)) return false;
        renderTargets_ = std::clamp<DWORD>(caps.NumSimultaneousRTs, 1, 4);
        for (int i = 0; i < 3; ++i) {
            if (FAILED(device_->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, backBufferFormat, D3DPOOL_DEFAULT, &ring_[i], nullptr))) return false;
            if (FAILED(ring_[i]->GetSurfaceLevel(0, &ringSurface_[i]))) return false;
        }
        ID3DBlob* vs = nullptr;
        ID3DBlob* ps = nullptr;
        HRESULT hr = Compile("VS", "vs_3_0", &vs);
        if (SUCCEEDED(hr)) hr = Compile("PS", "ps_3_0", &ps);
        if (SUCCEEDED(hr)) hr = device_->CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &vertexShader_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(static_cast<const DWORD*>(ps->GetBufferPointer()), &pixelShader_);
        SafeRelease(vs);
        SafeRelease(ps);
        if (FAILED(hr)) { drawError_ = hr; return false; }
        const D3DVERTEXELEMENT9 elements[]{{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
        if (FAILED(device_->CreateVertexDeclaration(elements, &declaration_))) return false;
        // A quad over the whole buffer, in clip space.
        const float quad[16]{-1, 1, 0, 1, 1, 1, 0, 1, -1, -1, 0, 1, 1, -1, 0, 1};
        if (FAILED(device_->CreateVertexBuffer(sizeof(quad), D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vertices_, nullptr))) return false;
        void* data = nullptr;
        if (FAILED(vertices_->Lock(0, sizeof(quad), &data, 0))) return false;
        std::memcpy(data, quad, sizeof(quad));
        vertices_->Unlock();
        if (FAILED(device_->CreateStateBlock(D3DSBT_ALL, &state_))) return false;
        return true;
    }

    void ReleaseDraw() {
        for (auto*& s : ringSurface_) SafeRelease(s);
        for (auto*& t : ring_) SafeRelease(t);
        SafeRelease(vertexShader_);
        SafeRelease(pixelShader_);
        SafeRelease(declaration_);
        SafeRelease(vertices_);
        SafeRelease(state_);
    }

    void Destroy() {
        SafeRelease(backBuffer_);
        SafeRelease(readback_);
        ReleaseDraw();
    }

    IDirect3DDevice9* device_;
    PresentCall call_{};
    bool canDraw_ = false;
    bool multisampled_ = false;
    int32_t drawError_ = 0;
    ULONG ownRefs_ = 0;
    DWORD renderTargets_ = 1;
    IDirect3DSurface9* backBuffer_ = nullptr;
    IDirect3DSurface9* readback_ = nullptr;
    IDirect3DTexture9* ring_[3]{};
    IDirect3DSurface9* ringSurface_[3]{};
    IDirect3DVertexShader9* vertexShader_ = nullptr;
    IDirect3DPixelShader9* pixelShader_ = nullptr;
    IDirect3DVertexDeclaration9* declaration_ = nullptr;
    IDirect3DVertexBuffer9* vertices_ = nullptr;
    IDirect3DStateBlock9* state_ = nullptr;
};

SRWLOCK g_lock = SRWLOCK_INIT;
Engine* g_engine = nullptr;
IDirect3DDevice9* g_engineDevice = nullptr;
thread_local bool t_releasing = false;   // Flatline itself is releasing (no hook work).

// Drops the engine. Its objects hold references on the device; with the game's
// last reference gone, this is what frees the device.
void DestroyEngine() {
    Engine* engine = g_engine;
    g_engine = nullptr;
    t_releasing = true;
    delete engine;
    t_releasing = false;
}

// ---------------------------------------------------------------------------
// Hooks: device creation, Reset, ResetEx, Release.
// ---------------------------------------------------------------------------

HookFn g_hook = nullptr;

constexpr int kSlots = 2;
struct Slots { void* target[kSlots]{}; void* original[kSlots]{}; };
Slots g_createSlots, g_createExSlots, g_resetSlots, g_resetExSlots, g_releaseSlots;

bool HookSlot(Slots& slots, void* target, void* const* detours) {
    if (!target || !g_hook) return false;
    for (int i = 0; i < kSlots; ++i) if (slots.target[i] == target) return true;
    for (int i = 0; i < kSlots; ++i) {
        if (slots.target[i]) continue;
        if (!g_hook(target, detours[i], &slots.original[i])) return false;
        slots.target[i] = target;
        return true;
    }
    return false;
}

// 1.60: motion clarity doesn't run on Direct3D 9, so the game's own V-SYNC
// choice is left alone (before, a device made with a mode on was made to wait).
void WantVsync(D3DPRESENT_PARAMETERS* params, DWORD behavior, D3DPRESENT_PARAMETERS& copy, D3DPRESENT_PARAMETERS*& use) {
    (void)behavior;
    (void)copy;
    use = params;
}

// Direct3D writes the sizes it picked back into the game's parameters.
void GiveBack(D3DPRESENT_PARAMETERS* params, const D3DPRESENT_PARAMETERS& copy, const D3DPRESENT_PARAMETERS* used) {
    if (!params || used != &copy) return;
    const UINT interval = params->PresentationInterval;
    *params = copy;
    params->PresentationInterval = interval;
}

using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using CreateDeviceExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ResetExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(IUnknown*);

template <int N>
HRESULT STDMETHODCALLTYPE CreateDeviceDetour(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD behavior, D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** device) {
    D3DPRESENT_PARAMETERS copy{};
    D3DPRESENT_PARAMETERS* use = nullptr;
    WantVsync(params, behavior, copy, use);
    const HRESULT hr = reinterpret_cast<CreateDeviceFn>(g_createSlots.original[N])(d3d, adapter, type, focus, behavior, use, device);
    GiveBack(params, copy, use);
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE CreateDeviceExDetour(IDirect3D9Ex* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD behavior, D3DPRESENT_PARAMETERS* params,
                                               D3DDISPLAYMODEEX* mode, IDirect3DDevice9Ex** device) {
    D3DPRESENT_PARAMETERS copy{};
    D3DPRESENT_PARAMETERS* use = nullptr;
    WantVsync(params, behavior, copy, use);
    const HRESULT hr = reinterpret_cast<CreateDeviceExFn>(g_createExSlots.original[N])(d3d, adapter, type, focus, behavior, use, mode, device);
    GiveBack(params, copy, use);
    return hr;
}

// Before a Reset: let go of Flatline's video memory on this device.
void BeforeReset(IDirect3DDevice9* device) {
    gpufence::ForgetD3D9(device);
    AcquireSRWLockExclusive(&g_lock);
    if (g_engine && g_engine->Device() == device) { DestroyEngine(); Reset(); }
    if (g_engineDevice == device) g_engineDevice = nullptr;
    ReleaseSRWLockExclusive(&g_lock);
}

template <int N>
HRESULT STDMETHODCALLTYPE ResetDetour(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) {
    BeforeReset(device);
    D3DPRESENT_PARAMETERS copy{};
    D3DPRESENT_PARAMETERS* use = nullptr;
    WantVsync(params, 0, copy, use);
    const HRESULT hr = reinterpret_cast<ResetFn>(g_resetSlots.original[N])(device, use);
    GiveBack(params, copy, use);
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE ResetExDetour(IDirect3DDevice9Ex* device, D3DPRESENT_PARAMETERS* params, D3DDISPLAYMODEEX* mode) {
    BeforeReset(device);
    D3DPRESENT_PARAMETERS copy{};
    D3DPRESENT_PARAMETERS* use = nullptr;
    WantVsync(params, 0, copy, use);
    const HRESULT hr = reinterpret_cast<ResetExFn>(g_resetExSlots.original[N])(device, use, mode);
    GiveBack(params, copy, use);
    return hr;
}

// The game let go of its device and only Flatline's objects hold it: free them
// (which frees the device) and tell the game it's gone, as it would be.
template <int N>
ULONG STDMETHODCALLTYPE ReleaseDetour(IUnknown* object) {
    const ULONG left = reinterpret_cast<ReleaseFn>(g_releaseSlots.original[N])(object);
    if (t_releasing || left == 0) return left;
    const ULONG markers = gpufence::D3D9Refs(object);   // 1.95: the load-based cap's.
    if (!g_engine && !markers) return left;
    AcquireSRWLockExclusive(&g_lock);
    ULONG result = left;
    const bool engine = g_engine && static_cast<IUnknown*>(g_engine->Device()) == object;
    if (left <= markers + (engine ? g_engine->OwnRefs() : 0)) {
        t_releasing = true;
        gpufence::ForgetD3D9(object);
        t_releasing = false;
        if (engine) {
            DestroyEngine();
            g_engineDevice = nullptr;
            Reset();
        }
        result = 0;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return result;
}

#define FLATLINE_D3D9_DETOURS(name) {reinterpret_cast<void*>(&name<0>), reinterpret_cast<void*>(&name<1>)}
void* const kCreateDetours[kSlots] FLATLINE_D3D9_DETOURS(CreateDeviceDetour);
void* const kCreateExDetours[kSlots] FLATLINE_D3D9_DETOURS(CreateDeviceExDetour);
void* const kResetDetours[kSlots] FLATLINE_D3D9_DETOURS(ResetDetour);
void* const kResetExDetours[kSlots] FLATLINE_D3D9_DETOURS(ResetExDetour);
void* const kReleaseDetours[kSlots] FLATLINE_D3D9_DETOURS(ReleaseDetour);
#undef FLATLINE_D3D9_DETOURS

void** VTable(void* object) { return *static_cast<void***>(object); }

} // namespace

void InstallFactory(IDirect3D9* d3d, bool ex, HookFn hook) {
    if (!d3d || !hook) return;
    g_hook = hook;
    HookSlot(g_createSlots, VTable(d3d)[16], kCreateDetours);
    if (ex) HookSlot(g_createExSlots, VTable(d3d)[20], kCreateExDetours);
}

void InstallDevice(IDirect3DDevice9* device, bool ex, HookFn hook) {
    if (!device || !hook) return;
    g_hook = hook;
    HookSlot(g_releaseSlots, VTable(device)[2], kReleaseDetours);
    HookSlot(g_resetSlots, VTable(device)[16], kResetDetours);
    if (ex) HookSlot(g_resetExSlots, VTable(device)[132], kResetExDetours);
}

bool Present(const PresentCall& call, HRESULT& result) {
    if (!Enabled()) {
        if (g_engine || g_engineDevice) {
            AcquireSRWLockExclusive(&g_lock);
            DestroyEngine();
            g_engineDevice = nullptr;
            Reset();
            ReleaseSRWLockExclusive(&g_lock);
        }
        return false;
    }
    IDirect3DDevice9* device = call.device;
    if (call.swapChain) {
        // Only the device's own swap chain (0): other windows the game draws to pass through.
        IDirect3DDevice9* owner = nullptr;
        if (FAILED(call.swapChain->GetDevice(&owner)) || !owner) return false;
        IDirect3DSwapChain9* first = nullptr;
        owner->GetSwapChain(0, &first);
        const bool primary = first == call.swapChain;
        SafeRelease(first);
        owner->Release();
        if (!primary) return false;
        device = owner;   // Still alive: the game holds it.
    }
    if (!device) return false;
    void* key = device;
    if (g_engineDevice != device) {
        AcquireSRWLockExclusive(&g_lock);
        DestroyEngine();
        g_engineDevice = device;
        ReleaseSRWLockExclusive(&g_lock);
    }
    if (Failed(key)) {
        if (g_engine) { AcquireSRWLockExclusive(&g_lock); DestroyEngine(); ReleaseSRWLockExclusive(&g_lock); }
        return false;
    }
    if (!g_engine) {
        auto* engine = new Engine(device);
        if (!engine->Init()) {
            Fail(key, core::kMotionApiD3D9, engine->error, engine->errorUnsupported);
            t_releasing = true;
            delete engine;
            t_releasing = false;
            return false;
        }
        AcquireSRWLockExclusive(&g_lock);
        g_engine = engine;
        ReleaseSRWLockExclusive(&g_lock);
    }
    g_engine->SetCall(call);
    if (!RunFrame(key, *g_engine)) {
        if (Failed(key)) { AcquireSRWLockExclusive(&g_lock); DestroyEngine(); ReleaseSRWLockExclusive(&g_lock); }
        return false;
    }
    result = g_engine->result;
    return true;
}

} // namespace flatline::motion::d3d9
