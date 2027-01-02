// FlatlinePacer.dll: steady motion's work on the graphics card (see steady_drawing.h).

#include "pacer/steady_drawing.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include "pacer/shader_compiler.h"
#include "core/steady_motion.h"
#include "pacer/steady_shader.h"

namespace flatline::motion {
namespace {

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

UINT Groups(UINT pixels) { return (pixels + 7) / 8; }

// The shaders' code, compiled once and kept while the game runs (Flatline's DLL stays in it).
// The thread that does it is on its own, so turning steady motion off never waits for it.
struct Code { const char* math; const char* pass; const char* entry; const char* target; };
constexpr Code kCode[]{
    {"", kSteadyGrayCode, "GrayCS", "cs_5_0"},
    {"", kSteadyHalfCode, "HalfCS", "cs_5_0"},
    {kAdvanceMatchCode, kSteadyMatchCode, "MatchCS", "cs_5_0"},
    {"", kSteadyChangedCode, "ChangedCS", "cs_5_0"},
    {"", kSteadyGatherCode, "GatherCS", "cs_5_0"},
    {kAdvanceRefineCode, kSteadyRefineCode, "RefineCS", "cs_5_0"},
    {kAdvanceSettleCode, kSteadyFollowCode, "FollowCS", "cs_5_0"},
    {kAdvanceSettleCode, kSteadySettleCode, "SettleCS", "cs_5_0"},
    {kAdvanceTornCode, kSteadyTornCode, "TornCS", "cs_5_0"},
    {kAdvanceStillCode, kSteadyStillCode, "StillCS", "cs_5_0"},
    {kAdvanceLandCode, kSteadyLandCode, "LandCS", "cs_5_0"},
    {kAdvanceShowCode, kSteadyShowCode, "ShowVS", "vs_5_0"},
    {kAdvanceShowCode, kSteadyShowCode, "ShowPS", "ps_5_0"},
};
enum CodeState : int { kCodeNone, kCodeMaking, kCodeMade, kCodeBroken };
ID3DBlob* g_code[std::size(kCode)]{};
HRESULT g_codeError = S_OK;
std::atomic<int> g_codeState{kCodeNone};

DWORD WINAPI CompileCode(void*) {
    for (size_t i = 0; i < std::size(kCode); ++i) {
        const std::string source = std::string(kSteadyShaderHead) + kCode[i].math + "\n" + kCode[i].pass;
        ID3DBlob* errors = nullptr;
        HRESULT hr = CompileShader(source.c_str(), source.size(), kCode[i].entry, kCode[i].target, &g_code[i], &errors);
        if (SUCCEEDED(hr) && !g_code[i]) hr = E_FAIL;
        if (FAILED(hr) && errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        SafeRelease(errors);
        if (FAILED(hr)) {
            g_codeError = hr;
            g_codeState.store(kCodeBroken, std::memory_order_release);
            return 1;
        }
    }
    g_codeState.store(kCodeMade, std::memory_order_release);
    return 0;
}

} // namespace

void SteadyDrawing::Image::Release() {
    SafeRelease(target); SafeRelease(write); SafeRelease(view); SafeRelease(texture);
}

void SteadyDrawing::GrayImage::Release() {
    for (auto*& m : mip) SafeRelease(m);
    for (auto*& w : write) SafeRelease(w);
    all.Release();
}

void SteadyDrawing::Stopwatch::Make(ID3D11Device* device) {
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    device->CreateQuery(&q, &disjoint);
    q.Query = D3D11_QUERY_TIMESTAMP;
    device->CreateQuery(&q, &start);
    device->CreateQuery(&q, &end);
    if (!disjoint || !start || !end) Release();   // Then nothing is measured.
}

void SteadyDrawing::Stopwatch::Release() {
    SafeRelease(disjoint); SafeRelease(start); SafeRelease(end);
    running = waiting = false;
}

void SteadyDrawing::Stopwatch::Begin(ID3D11DeviceContext* context) {
    if (!disjoint || waiting) return;
    context->Begin(disjoint);
    context->End(start);
    running = true;
}

void SteadyDrawing::Stopwatch::End(ID3D11DeviceContext* context) {
    if (!running) return;
    context->End(end);
    context->End(disjoint);
    running = false;
    waiting = true;
}

void SteadyDrawing::Stopwatch::Read(ID3D11DeviceContext* context, double& seconds) {
    if (!waiting) return;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    UINT64 from = 0, to = 0;
    if (context->GetData(disjoint, &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return;
    waiting = false;
    if (context->GetData(start, &from, sizeof(from), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(end, &to, sizeof(to), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || clock.Disjoint || !clock.Frequency || to < from) return;
    const double took = static_cast<double>(to - from) / static_cast<double>(clock.Frequency);
    if (took < 1) seconds = seconds > 0 ? seconds + (took - seconds) * 0.1 : took;
}

bool SteadyDrawing::Start(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (m_made || m_failed) return !m_failed;
    if (!m_dev) {
        if (device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return Broken(DXGI_ERROR_UNSUPPORTED);
        m_dev = device;
        m_dev->AddRef();
        m_ctx = context;
        m_ctx->AddRef();
        m_compareWatch.Make(m_dev);
        m_showWatch.Make(m_dev);
    }
    int none = kCodeNone;
    if (g_codeState.compare_exchange_strong(none, kCodeMaking)) {
        const HANDLE thread = CreateThread(nullptr, 0, CompileCode, nullptr, 0, nullptr);
        if (!thread) { g_codeState.store(kCodeNone); return Broken(HRESULT_FROM_WIN32(GetLastError())); }
        CloseHandle(thread);
    }
    const int state = g_codeState.load(std::memory_order_acquire);
    if (state == kCodeBroken) return Broken(g_codeError);
    return state != kCodeMade || MakeShaders();
}

void SteadyDrawing::Stop() {
    ReleaseImages();
    m_compareWatch.Release();
    m_showWatch.Release();
    SafeRelease(m_gray); SafeRelease(m_half); SafeRelease(m_match); SafeRelease(m_follow); SafeRelease(m_changed); SafeRelease(m_gather);
    SafeRelease(m_refine); SafeRelease(m_settle); SafeRelease(m_torn); SafeRelease(m_still); SafeRelease(m_land); SafeRelease(m_vs); SafeRelease(m_show);
    SafeRelease(m_constants); SafeRelease(m_showConstants); SafeRelease(m_smooth);
    SafeRelease(m_ctx); SafeRelease(m_dev);
    m_made = m_failed = false;
}

bool SteadyDrawing::MakeShaders() {
    HRESULT hr = S_OK;
    ID3D11ComputeShader** const compute[]{&m_gray, &m_half, &m_match, &m_changed, &m_gather, &m_refine, &m_follow, &m_settle, &m_torn, &m_still, &m_land};
    static_assert(std::size(compute) + 2 == std::size(kCode));
    for (size_t i = 0; i < std::size(compute) && SUCCEEDED(hr); ++i) hr = m_dev->CreateComputeShader(g_code[i]->GetBufferPointer(), g_code[i]->GetBufferSize(), nullptr, compute[i]);
    ID3DBlob* const vertex = g_code[std::size(compute)];
    ID3DBlob* const pixel = g_code[std::size(compute) + 1];
    if (SUCCEEDED(hr)) hr = m_dev->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &m_vs);
    if (SUCCEEDED(hr)) hr = m_dev->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &m_show);
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(SteadyConstants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (SUCCEEDED(hr)) hr = m_dev->CreateBuffer(&cb, nullptr, &m_constants);
    if (SUCCEEDED(hr)) hr = m_dev->CreateBuffer(&cb, nullptr, &m_showConstants);
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = m_dev->CreateSamplerState(&s, &m_smooth);
    if (FAILED(hr)) return Broken(hr);
    return m_made = true;
}

bool SteadyDrawing::Make(Image& image, UINT width, UINT height, DXGI_FORMAT format, UINT bind) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width; d.Height = height; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = format; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | bind;
    HRESULT hr = m_dev->CreateTexture2D(&d, nullptr, &image.texture);
    if (SUCCEEDED(hr)) hr = m_dev->CreateShaderResourceView(image.texture, nullptr, &image.view);
    if (SUCCEEDED(hr) && (bind & D3D11_BIND_UNORDERED_ACCESS)) hr = m_dev->CreateUnorderedAccessView(image.texture, nullptr, &image.write);
    if (SUCCEEDED(hr) && (bind & D3D11_BIND_RENDER_TARGET)) hr = m_dev->CreateRenderTargetView(image.texture, nullptr, &image.target);
    return SUCCEEDED(hr) || Broken(hr);
}

bool SteadyDrawing::MakeGray(GrayImage& image, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width; d.Height = height; d.MipLevels = kLevels; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16G16_FLOAT; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    HRESULT hr = m_dev->CreateTexture2D(&d, nullptr, &image.all.texture);
    if (SUCCEEDED(hr)) hr = m_dev->CreateShaderResourceView(image.all.texture, nullptr, &image.all.view);
    for (UINT i = 0; i < kLevels && SUCCEEDED(hr); ++i) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = d.Format;
        v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        v.Texture2D.MostDetailedMip = i;
        v.Texture2D.MipLevels = 1;
        hr = m_dev->CreateShaderResourceView(image.all.texture, &v, &image.mip[i]);
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = d.Format;
        u.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        u.Texture2D.MipSlice = i;
        if (SUCCEEDED(hr)) hr = m_dev->CreateUnorderedAccessView(image.all.texture, &u, &image.write[i]);
    }
    return SUCCEEDED(hr) || Broken(hr);
}

void SteadyDrawing::ReleaseImages() {
    for (auto& i : m_frame) i.Release();
    for (auto& i : m_grays) i.Release();
    for (auto& i : m_flow) i.Release();
    for (auto& i : m_stay) i.Release();
    for (auto& i : m_raw) i.Release();
    m_exact.Release();
    for (auto& i : m_landing) i.Release();
    for (auto& i : m_blocks) i.Release();
    m_followShare.Release(); m_tornShare.Release(); m_out.Release();
    SafeRelease(m_answer);
    m_width = m_height = 0;
    Forget();
}

void SteadyDrawing::Forget() { m_frames = 0; m_comparing = false; }

bool SteadyDrawing::Fit(UINT width, UINT height, DXGI_FORMAT format, int encoding, double peakNits) {
    if (!Ready() || m_failed) return false;
    if (width < 128 || height < 128) { Forget(); return false; }   // Nothing to compare in a window this small (a launcher's, say).
    // scRGB counts light in units of 80 nits.
    const float linear = encoding == 1 ? static_cast<float>(80.0 / (peakNits > 0 ? peakNits : 1000.0)) : 0.0f;
    if (width == m_width && height == m_height && format == m_format && encoding == m_encoding) {
        m_linearScale = linear;
        return true;
    }
    ReleaseImages();
    m_format = format; m_encoding = encoding; m_linearScale = linear;
    const UINT scale = std::max(1u, static_cast<UINT>(std::lround(static_cast<double>(height) / smallHeight)));
    m_scale = static_cast<float>(scale);
    m_grayWidth = std::max(1u, width / scale);
    m_grayHeight = std::max(1u, height / scale);
    m_cellsWide = (m_grayWidth + 3) / 4;
    m_cellsHigh = (m_grayHeight + 3) / 4;
    constexpr UINT kWrite = D3D11_BIND_UNORDERED_ACCESS;
    constexpr DXGI_FORMAT kFour = DXGI_FORMAT_R16G16B16A16_FLOAT;
    bool ok = true;
    for (auto& i : m_frame) ok = ok && Make(i, width, height, format, 0);
    for (auto& i : m_grays) ok = ok && MakeGray(i, m_grayWidth, m_grayHeight);
    for (auto& i : m_flow) ok = ok && Make(i, m_cellsWide, m_cellsHigh, kFour, kWrite);
    for (auto& i : m_stay) ok = ok && Make(i, width, height, DXGI_FORMAT_R8_UNORM, kWrite);
    for (UINT l = 0; l < kLevels; ++l) ok = ok && Make(m_raw[l], (std::max(1u, m_grayWidth >> l) + 3) / 4, (std::max(1u, m_grayHeight >> l) + 3) / 4, kFour, kWrite);
    ok = ok && Make(m_exact, m_cellsWide, m_cellsHigh, kFour, kWrite);
    for (auto& i : m_landing) ok = ok && Make(i, m_cellsWide, m_cellsHigh, kFour, kWrite);
    ok = ok && Make(m_blocks[0], Groups(m_grayWidth), Groups(m_grayHeight), DXGI_FORMAT_R8_UNORM, kWrite) &&
         Make(m_blocks[1], Groups(Groups(m_grayWidth)), Groups(Groups(m_grayHeight)), DXGI_FORMAT_R8_UNORM, kWrite) &&
         Make(m_followShare, 1, 1, DXGI_FORMAT_R32G32_FLOAT, kWrite) && Make(m_tornShare, 1, 1, DXGI_FORMAT_R32G32_FLOAT, kWrite) &&
         Make(m_out, width, height, format, D3D11_BIND_RENDER_TARGET);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = 2; d.Height = d.MipLevels = d.ArraySize = 1;
    d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HRESULT hr = S_OK;
    d.Format = DXGI_FORMAT_R32G32_FLOAT;
    if (ok) hr = m_dev->CreateTexture2D(&d, nullptr, &m_answer);
    if (!ok || FAILED(hr)) {
        ReleaseImages();
        return ok ? Broken(hr) : false;
    }
    m_width = width; m_height = height;
    return true;
}

SteadyConstants SteadyDrawing::Constants() const {
    SteadyConstants c;
    c.size[0] = static_cast<int32_t>(m_width); c.size[1] = static_cast<int32_t>(m_height);
    c.gray[0] = static_cast<int32_t>(m_grayWidth); c.gray[1] = static_cast<int32_t>(m_grayHeight);
    c.cells[0] = static_cast<int32_t>(m_cellsWide); c.cells[1] = static_cast<int32_t>(m_cellsHigh);
    c.scale = m_scale;
    c.linearScale = m_linearScale;
    c.curve = m_encoding == 1 ? 1.0f : m_encoding == 2 ? 6.0f : 2.0f;
    return c;
}

void SteadyDrawing::Set(ID3D11Buffer* buffer, const SteadyConstants& constants) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    memcpy(mapped.pData, &constants, sizeof(constants));
    m_ctx->Unmap(buffer, 0);
}

void SteadyDrawing::Run(ID3D11ComputeShader* shader, UINT width, UINT height, ID3D11UnorderedAccessView* const* out, UINT outs) {
    ID3D11UnorderedAccessView* none[3]{};
    m_ctx->CSSetShader(shader, nullptr, 0);
    m_ctx->CSSetUnorderedAccessViews(0, outs, out, nullptr);
    m_ctx->Dispatch(Groups(width), Groups(height), 1);
    m_ctx->CSSetUnorderedAccessViews(0, outs, none, nullptr);
}

void SteadyDrawing::Compare(ID3D11Texture2D* frame) {
    if (!m_width || m_comparing) return;
    m_compareWatch.Read(m_ctx, compareSeconds);
    m_compareWatch.Begin(m_ctx);
    m_ctx->CopyResource(m_frame[2].texture, frame);
    m_alone = m_frames == 0;
    if (m_alone) {
        const float nothing[4]{};
        const float unknown[4]{0, 0, 2, 0};   // CarryShare.
        m_ctx->ClearUnorderedAccessViewFloat(m_flow[0].write, unknown);
        m_ctx->ClearUnorderedAccessViewFloat(m_stay[0].write, nothing);
    }
    SteadyConstants c = Constants();
    c.coarsest = kLevels - 1;
    Set(m_constants, c);
    m_ctx->CSSetConstantBuffers(0, 1, &m_constants);
    m_ctx->CSSetSamplers(0, 1, &m_smooth);
    const auto view = [this](UINT slot, ID3D11ShaderResourceView* v) { m_ctx->CSSetShaderResources(slot, 1, &v); };

    view(0, m_frame[2].view);
    view(9, m_stay[0].view);
    Run(m_gray, m_grayWidth, m_grayHeight, &m_grays[1].write[0], 1);
    for (int l = 1; l < kLevels; ++l) {
        c.level = l;
        Set(m_constants, c);
        view(15, m_grays[1].mip[l - 1]);
        Run(m_half, std::max(1u, m_grayWidth >> l), std::max(1u, m_grayHeight >> l), &m_grays[1].write[l], 1);
    }
    view(15, nullptr);
    if (!m_alone) {
        view(1, m_frame[0].view);
        view(3, m_grays[1].all.view);
        view(4, m_grays[0].all.view);
        view(7, m_flow[0].view);
        for (int l = kLevels - 1; l >= 0; --l) {
            c.level = l;
            Set(m_constants, c);
            view(5, l < kLevels - 1 ? m_raw[l + 1].view : nullptr);
            Run(m_match, (std::max(1u, m_grayWidth >> l) + 3) / 4, (std::max(1u, m_grayHeight >> l) + 3) / 4, &m_raw[l].write, 1);
        }
        Run(m_changed, Groups(m_grayWidth), Groups(m_grayHeight), &m_blocks[0].write, 1);
        view(14, m_blocks[0].view);
        Run(m_gather, Groups(Groups(m_grayWidth)), Groups(Groups(m_grayHeight)), &m_blocks[1].write, 1);
        view(14, m_blocks[1].view);
        view(5, m_raw[0].view);
        if (m_scale > 1) {
            Run(m_refine, m_cellsWide, m_cellsHigh, &m_exact.write, 1);
            view(5, m_exact.view);
        }
        Run(m_follow, 1, 1, &m_followShare.write, 1);
        view(10, m_followShare.view);
        Run(m_settle, m_cellsWide, m_cellsHigh, &m_flow[1].write, 1);
        view(6, m_flow[1].view);
        Run(m_torn, 1, 1, &m_tornShare.write, 1);
        Run(m_still, m_width, m_height, &m_stay[1].write, 1);
        m_ctx->CopySubresourceRegion(m_answer, 0, 0, 0, 0, m_followShare.texture, 0, nullptr);
        m_ctx->CopySubresourceRegion(m_answer, 0, 1, 0, 0, m_tornShare.texture, 0, nullptr);
    }
    ID3D11ShaderResourceView* none[16]{};
    m_ctx->CSSetShaderResources(0, 16, none);
    m_compareWatch.End(m_ctx);
    m_ctx->Flush();
    m_comparing = true;
}

SteadyDrawing::Result SteadyDrawing::Finish() {
    Result r;
    if (!m_comparing) return r;
    if (m_alone) { r.done = true; r.follow = 0; return r; }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = m_ctx->Map(m_answer, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return r;
    if (FAILED(hr)) { Broken(hr); return r; }
    float answer[3]{};
    memcpy(answer, mapped.pData, sizeof(answer));
    m_ctx->Unmap(m_answer, 0);
    r.follow = answer[0];
    r.same = answer[1] == 0;
    r.torn = answer[2] > spikebuster::core::kTornMost;
    r.done = true;
    return r;
}

void SteadyDrawing::Keep(bool keep, bool asIs) {
    if (!m_comparing) return;
    m_comparing = false;
    if (!keep) return;
    std::rotate(m_frame, m_frame + 2, m_frame + 3);   // It is 0 now, and the oldest one is written next.
    std::swap(m_grays[0], m_grays[1]);
    if (!m_alone) {
        std::swap(m_flow[0], m_flow[1]);
        std::swap(m_stay[0], m_stay[1]);
    }
    m_asIs = asIs;
    m_frames = std::min(m_frames + 1, 2);
}

ID3D11ShaderResourceView* SteadyDrawing::Show(float advance, bool split) {
    if (!m_width || m_frames == 0) return nullptr;
    m_showWatch.Read(m_ctx, showSeconds);
    m_showWatch.Begin(m_ctx);
    SteadyConstants c = Constants();
    c.advance = m_frames < 2 || m_asIs ? 0.0f : advance;
    if (split) c.split = static_cast<float>(m_width / 2);
    Set(m_constants, c);
    m_ctx->CSSetConstantBuffers(0, 1, &m_constants);
    m_ctx->CSSetShaderResources(6, 1, &m_flow[0].view);
    ID3D11UnorderedAccessView* out[3]{m_landing[0].write, m_landing[1].write, m_landing[2].write};
    Run(m_land, m_cellsWide, m_cellsHigh, out, 3);
    ID3D11ShaderResourceView* none[14]{};
    m_ctx->CSSetShaderResources(0, 14, none);

    ID3D11ShaderResourceView* views[14]{};
    views[0] = m_frame[0].view;
    views[1] = m_frame[std::min(1, m_frames - 1)].view;
    views[8] = m_stay[0].view;
    for (int i = 0; i < 3; ++i) views[11 + i] = m_landing[i].view;
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(m_width), static_cast<float>(m_height), 0, 1};
    m_ctx->RSSetViewports(1, &viewport);
    m_ctx->OMSetRenderTargets(1, &m_out.target, nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(m_vs, nullptr, 0);
    m_ctx->PSSetShader(m_show, nullptr, 0);
    Set(m_showConstants, c);
    m_ctx->PSSetConstantBuffers(0, 1, &m_showConstants);
    m_ctx->PSSetSamplers(0, 1, &m_smooth);
    m_ctx->PSSetShaderResources(0, 14, views);
    m_ctx->Draw(3, 0);
    m_ctx->PSSetShaderResources(0, 14, none);
    ID3D11RenderTargetView* noTarget = nullptr;
    m_ctx->OMSetRenderTargets(1, &noTarget, nullptr);
    m_showWatch.End(m_ctx);
    return m_out.view;
}

} // namespace flatline::motion
