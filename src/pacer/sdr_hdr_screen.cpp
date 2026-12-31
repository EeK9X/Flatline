#include "pacer/sdr_hdr_screen.h"
#include "pacer/sdr_hdr_shared.h"

#include <d3d11_1.h>
#include <d3d9.h>

#include <atomic>
#include <cstring>
#include <memory>

#include "core/hdr.h"
#include "pacer/motion_loop.h"

namespace flatline::sdrhdr::screen {
namespace {

namespace core = spikebuster::core;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

constexpr wchar_t kWindowClass[] = L"FlatlineHdrScreen";
constexpr ULONGLONG kStaleMs = 500;   // The game stopped presenting: its own window shows.
constexpr int kGiveUp = 3;

// ---------------------------------------------------------------------------
// The window. It lives on a thread of its own, because a game's present thread may never look at its messages.
// ---------------------------------------------------------------------------

std::atomic<HWND> g_window{nullptr}, g_game{nullptr};
std::atomic<ULONGLONG> g_shownAt{0};   // The last frame's time, 0: show nothing.
HANDLE g_windowReady = nullptr;

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    default: return DefWindowProcW(window, message, wParam, lParam);
    }
}

// Keeps the window over the game's picture and right above the game, so other windows and overlays stay on top.
void Follow(HWND window) {
    const HWND game = g_game;
    const ULONGLONG at = g_shownAt;
    RECT client{};
    POINT corner{};
    const bool show = at && GetTickCount64() - at < kStaleMs && game && IsWindowVisible(game) && !IsIconic(game) &&
                      GetClientRect(game, &client) && client.right > 0 && client.bottom > 0 && ClientToScreen(game, &corner);
    if (!show) {
        if (IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
        return;
    }
    const HWND root = GetAncestor(game, GA_ROOT);
    const HWND above = GetWindow(root, GW_HWNDPREV);
    RECT now{};
    GetWindowRect(window, &now);
    const bool placed = now.left == corner.x && now.top == corner.y && now.right - now.left == client.right && now.bottom - now.top == client.bottom;
    if (placed && above == window && IsWindowVisible(window)) return;
    const bool topmost = (GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos(window, above == window ? nullptr : above ? above : topmost ? HWND_TOPMOST : HWND_TOP, corner.x, corner.y, client.right, client.bottom,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW | (above == window ? SWP_NOZORDER : 0u));
}

DWORD WINAPI WindowThread(void*) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WindowProc;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&WindowProc), &wc.hInstance);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);
    const HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT, kWindowClass, L"", WS_POPUP, 0, 0, 16, 16,
                                        nullptr, nullptr, wc.hInstance, nullptr);
    if (window) SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
    g_window = window;
    SetEvent(g_windowReady);
    for (MSG message{}; window && message.message != WM_QUIT;) {
        // Eight times a second is enough while nothing is shown.
        MsgWaitForMultipleObjects(0, nullptr, FALSE, g_shownAt ? 8 : 125, QS_ALLINPUT);
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        Follow(window);
    }
    return 0;
}

bool OpenWindow() {
    if (g_windowReady) return g_window != nullptr;
    g_windowReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE thread = g_windowReady ? CreateThread(nullptr, 0, &WindowThread, nullptr, 0, nullptr) : nullptr;
    if (!thread) return false;
    CloseHandle(thread);
    WaitForSingleObject(g_windowReady, 2000);
    return g_window != nullptr;
}

// ---------------------------------------------------------------------------
// The drawing, on the game's present thread. A BGRA picture goes in.
// ---------------------------------------------------------------------------

class Screen {
public:
    ~Screen() { Close(); }

    // `rows` is the first row, `pitch` the bytes to the next one (negative: the picture is upside down).
    bool Show(HWND game, const uint8_t* rows, ptrdiff_t pitch, UINT width, UINT height) {
        const OwnCalls own;
        if (!OpenWindow() || !Ready(width, height)) return false;
        D3D11_MAPPED_SUBRESOURCE to{};
        if (FAILED(m_ctx->Map(m_upload, 0, D3D11_MAP_WRITE_DISCARD, 0, &to))) return false;
        for (UINT y = 0; y < height; ++y) memcpy(static_cast<uint8_t*>(to.pData) + static_cast<size_t>(y) * to.RowPitch, rows + static_cast<ptrdiff_t>(y) * pitch, static_cast<size_t>(width) * 4);
        m_ctx->Unmap(m_upload, 0);
        m_ctx->CopyResource(m_picture->Input(), m_upload);
        m_picture->Draw();
        if (FAILED(m_swap->Present(0, 0))) return false;
        g_game = game;
        g_shownAt = GetTickCount64();
        return true;
    }

    void Close() {
        g_shownAt = 0;
        const OwnCalls own;
        m_picture.reset();
        SafeRelease(m_upload); SafeRelease(m_swap); SafeRelease(m_ctx); SafeRelease(m_dev);
        m_width = m_height = 0;
    }

private:
    bool Ready(UINT width, UINT height) {
        if (m_picture && width == m_width && height == m_height) return true;
        m_width = m_height = 0;
        if (!m_dev) {
            const HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
            const auto create = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice"))) : nullptr;
            if (!create) return false;
            for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
                if (!m_dev && FAILED(create(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &m_dev, nullptr, &m_ctx))) m_dev = nullptr;
            if (!m_dev) return false;
        }
        m_picture.reset();
        SafeRelease(m_upload);
        if (m_swap) {
            m_ctx->ClearState();
            m_ctx->Flush();
            if (FAILED(m_swap->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) SafeRelease(m_swap);
        }
        if (!m_swap && !MakeSwapChain(width, height)) return false;
        D3D11_TEXTURE2D_DESC tex{};
        tex.Width = width; tex.Height = height; tex.MipLevels = 1; tex.ArraySize = 1;
        tex.Format = DXGI_FORMAT_B8G8R8A8_UNORM; tex.SampleDesc.Count = 1; tex.Usage = D3D11_USAGE_DYNAMIC;
        tex.BindFlags = D3D11_BIND_SHADER_RESOURCE; tex.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(m_dev->CreateTexture2D(&tex, nullptr, &m_upload))) { m_upload = nullptr; return false; }
        m_picture = OwnPicture::Make(m_swap, m_dev);
        if (!m_picture) return false;
        m_width = width;
        m_height = height;
        return true;
    }

    bool MakeSwapChain(UINT width, UINT height) {
        IDXGIFactory1* factory = flatline::motion::NewDxgiFactory();
        IDXGIFactory2* factory2 = nullptr;
        if (factory && SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2))) && factory2) {
            DXGI_SWAP_CHAIN_DESC1 d{};
            d.Width = width; d.Height = height; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            d.SampleDesc.Count = 1;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.BufferCount = 3;
            d.Scaling = DXGI_SCALING_STRETCH;   // The game's picture may be smaller than its window.
            d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            if (FAILED(factory2->CreateSwapChainForHwnd(m_dev, g_window, &d, nullptr, nullptr, &m_swap))) m_swap = nullptr;
            else factory2->MakeWindowAssociation(g_window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        }
        SafeRelease(factory2);
        SafeRelease(factory);
        return m_swap != nullptr;
    }

    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    IDXGISwapChain1* m_swap = nullptr;
    ID3D11Texture2D* m_upload = nullptr;
    std::unique_ptr<OwnPicture> m_picture;
    UINT m_width = 0, m_height = 0;
};

// Never destroyed as the game exits: Direct3D may be gone by then.
Screen& TheScreen() { static Screen* const s_screen = new Screen; return *s_screen; }

int g_failures = 0;   // In a row. After three the game stays SDR.

// Whether this frame should be shown in HDR; says on the HDR tab why not.
bool Start(HWND window, const wchar_t* api) {
    core::PacerBlock* b = flatline::motion::HostInfo().block;
    if (!b || !window || OnVulkan(api)) return false;   // DXVK and Zink: the Vulkan part sees that game.
    const bool shown = g_shownAt != 0;
    if (!Wanted()) {
        if (shown) TheScreen().Close();
        WriteState(core::kSdrHdrOff);
        return false;
    }
    if (!AtStart()) { WriteState(core::kSdrHdrUnsupported, core::kSdrHdrReasonApi); return false; }
    static ULONGLONG s_checked = 0;
    static int32_t s_tool = core::kSdrHdrReasonNone;
    if (const ULONGLONG now = GetTickCount64(); !s_checked || now - s_checked > 5000) { s_checked = now; s_tool = ToolReason(); }
    FollowDisplay(window, false);
    b->sdrHdrSeen = 1;
    int32_t state = core::kSdrHdrRunning, reason = core::kSdrHdrReasonNone;
    if (s_tool) { state = core::kSdrHdrBlocked; reason = s_tool; }
    else if (g_failures >= kGiveUp) state = core::kSdrHdrFailed;
    else if (!DisplayInHdr()) state = core::kSdrHdrDisplaySdr;
    if (state == core::kSdrHdrRunning) return true;
    g_shownAt = 0;
    WriteState(state, reason);
    return false;
}

// After Start said yes.
void Done(bool shown) {
    g_failures = shown ? 0 : g_failures + 1;
    if (!shown) { TheScreen().Close(); return; }
    WriteState(core::kSdrHdrRunning);
    if (auto* b = flatline::motion::HostInfo().block) {
        b->hdrSignal = static_cast<int32_t>(core::HdrSignal::Scrgb);
        b->hdrGuessed = 0;
        b->hdrMadeBy = static_cast<int32_t>(core::HdrMadeBy::Flatline);
    }
}

void CantConvert(int32_t reason) {
    g_shownAt = 0;
    WriteState(core::kSdrHdrUnsupported, reason);
}

// ---------------------------------------------------------------------------
// Direct3D 9
// ---------------------------------------------------------------------------

ULONG RefCount(IUnknown* object) { object->AddRef(); return object->Release(); }

struct Grab9 {
    IDirect3DDevice9* device = nullptr;   // Not held: it goes with ForgetD3D9.
    D3DSURFACE_DESC like{};
    IDirect3DSurface9* copy = nullptr;    // Multisampled pictures can't be read back; this is also where they are resolved.
    IDirect3DSurface9* read[2]{};
    bool filled[2]{};
    int next = 0;
} g_grab9;
std::atomic<IUnknown*> g_device9{nullptr};   // For D3D9Refs, asked on every Release of a device.
std::atomic<ULONG> g_refs9{0};
SRWLOCK g_lock9 = SRWLOCK_INIT;

void Free9Locked() {
    g_device9 = nullptr;
    g_refs9 = 0;
    SafeRelease(g_grab9.copy);
    for (auto*& s : g_grab9.read) SafeRelease(s);
    g_grab9 = {};
}

bool Ready9Locked(IDirect3DDevice9* device, const D3DSURFACE_DESC& back) {
    Grab9& g = g_grab9;
    if (g.device == device && g.copy && g.like.Width == back.Width && g.like.Height == back.Height && g.like.Format == back.Format) return true;
    Free9Locked();
    const ULONG before = RefCount(device);
    bool ok = SUCCEEDED(device->CreateRenderTarget(back.Width, back.Height, back.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g.copy, nullptr));
    for (auto*& s : g.read) ok = ok && SUCCEEDED(device->CreateOffscreenPlainSurface(back.Width, back.Height, back.Format, D3DPOOL_SYSTEMMEM, &s, nullptr));
    g.device = device;
    g.like = back;
    g_refs9 = RefCount(device) - before;
    g_device9 = device;
    if (!ok) Free9Locked();
    return ok;
}

bool Show9(IDirect3DDevice9* device, IDirect3DSurface9* back, const D3DSURFACE_DESC& desc, HWND window) {
    AcquireSRWLockExclusive(&g_lock9);
    bool ok = Ready9Locked(device, desc);
    Grab9& g = g_grab9;
    if (ok) {
        const int now = g.next, before = 1 - now;
        ok = SUCCEEDED(device->StretchRect(back, nullptr, g.copy, nullptr, D3DTEXF_NONE)) && SUCCEEDED(device->GetRenderTargetData(g.copy, g.read[now]));
        g.filled[now] = ok;
        g.next = before;
        D3DLOCKED_RECT rows{};
        const int shown = g.filled[before] ? before : now;   // The first frame has none before it.
        if (ok && SUCCEEDED(g.read[shown]->LockRect(&rows, nullptr, D3DLOCK_READONLY))) {
            ok = TheScreen().Show(window, static_cast<const uint8_t*>(rows.pBits), rows.Pitch, desc.Width, desc.Height);
            g.read[shown]->UnlockRect();
        } else {
            ok = false;
        }
    }
    ReleaseSRWLockExclusive(&g_lock9);
    return ok;
}

// ---------------------------------------------------------------------------
// OpenGL. Loaded by name: the DLL imports no graphics library.
// ---------------------------------------------------------------------------

namespace gl {
constexpr unsigned kReadBuffer = 0x0C02, kPackSwapBytes = 0x0D00, kPackRowLength = 0x0D02, kPackSkipRows = 0x0D03, kPackSkipPixels = 0x0D04, kPackAlignment = 0x0D05,
                   kBack = 0x0405, kBgra = 0x80E1, kUnsignedByte = 0x1401, kPackBuffer = 0x88EB, kPackBufferBinding = 0x88ED, kReadFramebuffer = 0x8CA8,
                   kReadFramebufferBinding = 0x8CAA, kStreamRead = 0x88E1, kReadOnly = 0x88B8;

void(WINAPI* getIntegerv)(unsigned, int*);
void(WINAPI* pixelStorei)(unsigned, int);
void(WINAPI* readBuffer)(unsigned);
void(WINAPI* readPixels)(int, int, int, int, unsigned, unsigned, void*);
HGLRC(WINAPI* currentContext)();
void(WINAPI* genBuffers)(int, unsigned*);
void(WINAPI* deleteBuffers)(int, const unsigned*);
void(WINAPI* bindBuffer)(unsigned, unsigned);
void(WINAPI* bufferData)(unsigned, ptrdiff_t, const void*, unsigned);
void*(WINAPI* mapBuffer)(unsigned, unsigned);
unsigned char(WINAPI* unmapBuffer)(unsigned);
void(WINAPI* bindFramebuffer)(unsigned, unsigned);

// Asked again for each context: two of different drivers have different functions.
bool Load() {
    const HMODULE dll = GetModuleHandleW(L"opengl32.dll");
    if (!dll) return false;
    const auto extension = reinterpret_cast<PROC(WINAPI*)(LPCSTR)>(reinterpret_cast<void*>(GetProcAddress(dll, "wglGetProcAddress")));
    const auto plain = [&](const char* name, auto& fn) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, name))); return fn != nullptr; };
    const auto more = [&](const char* name, auto& fn) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(extension(name))); return fn != nullptr; };
    return extension && plain("glGetIntegerv", getIntegerv) && plain("glPixelStorei", pixelStorei) && plain("glReadBuffer", readBuffer) && plain("glReadPixels", readPixels) &&
           plain("wglGetCurrentContext", currentContext) && more("glGenBuffers", genBuffers) && more("glDeleteBuffers", deleteBuffers) && more("glBindBuffer", bindBuffer) &&
           more("glBufferData", bufferData) && more("glMapBuffer", mapBuffer) && more("glUnmapBuffer", unmapBuffer) && more("glBindFramebuffer", bindFramebuffer);
}

struct Grab {
    HGLRC context = nullptr;
    bool usable = false;
    UINT width = 0, height = 0;
    unsigned buffers[2]{};
    bool filled[2]{};
    int next = 0;
} g_grab;

// What the reading changes, put back as it goes.
struct Kept {
    static constexpr unsigned kStore[]{kPackSwapBytes, kPackRowLength, kPackSkipRows, kPackSkipPixels, kPackAlignment};
    int buffer = 0, framebuffer = 0, from = 0, store[5]{};
    Kept() {
        getIntegerv(kPackBufferBinding, &buffer);
        getIntegerv(kReadFramebufferBinding, &framebuffer);
        for (int i = 0; i < 5; ++i) { getIntegerv(kStore[i], &store[i]); pixelStorei(kStore[i], kStore[i] == kPackAlignment ? 4 : 0); }
        bindFramebuffer(kReadFramebuffer, 0);
        getIntegerv(kReadBuffer, &from);   // The window's own: each framebuffer has one.
        readBuffer(kBack);
    }
    ~Kept() {
        readBuffer(static_cast<unsigned>(from));
        bindFramebuffer(kReadFramebuffer, static_cast<unsigned>(framebuffer));
        for (int i = 0; i < 5; ++i) pixelStorei(kStore[i], store[i]);
        bindBuffer(kPackBuffer, static_cast<unsigned>(buffer));
    }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
};

bool Usable() {
    Grab& g = g_grab;
    if (g.context && currentContext && currentContext() == g.context) return g.usable;
    g = {};   // The buffers of an earlier context went with it.
    g.usable = Load();
    g.context = currentContext ? currentContext() : nullptr;
    return g.usable && g.context;
}

bool Show(HWND window, UINT width, UINT height) {
    Grab& g = g_grab;
    const Kept kept;
    const ptrdiff_t row = static_cast<ptrdiff_t>(width) * 4;
    if (g.width != width || g.height != height) {
        if (g.buffers[0]) deleteBuffers(2, g.buffers);
        genBuffers(2, g.buffers);
        for (const unsigned b : g.buffers) { bindBuffer(kPackBuffer, b); bufferData(kPackBuffer, row * static_cast<ptrdiff_t>(height), nullptr, kStreamRead); }
        g.filled[0] = g.filled[1] = false;
        g.width = width;
        g.height = height;
    }
    const int now = g.next, before = 1 - now;
    bindBuffer(kPackBuffer, g.buffers[now]);
    readPixels(0, 0, static_cast<int>(width), static_cast<int>(height), kBgra, kUnsignedByte, nullptr);
    g.filled[now] = true;
    g.next = before;
    bindBuffer(kPackBuffer, g.buffers[g.filled[before] ? before : now]);
    const auto* rows = static_cast<const uint8_t*>(mapBuffer(kPackBuffer, kReadOnly));
    if (!rows) return false;
    const bool ok = TheScreen().Show(window, rows + row * static_cast<ptrdiff_t>(height - 1), -row, width, height);   // OpenGL starts at the bottom.
    unmapBuffer(kPackBuffer);
    return ok;
}
} // namespace gl

} // namespace

void PresentD3D9(IDirect3DDevice9* device, IDirect3DSwapChain9* swapChain, HWND window) {
    IDirect3DDevice9* held = nullptr;
    if (swapChain && SUCCEEDED(swapChain->GetDevice(&held))) device = held;
    IDirect3DSwapChain9* chain = swapChain;
    if (chain) chain->AddRef();
    else if (!device || FAILED(device->GetSwapChain(0, &chain))) chain = nullptr;
    if (!Wanted()) ForgetD3D9(device);
    D3DPRESENT_PARAMETERS params{};
    if (chain && SUCCEEDED(chain->GetPresentParameters(&params)) && Start(window ? window : params.hDeviceWindow, L"d3d9.dll")) {
        IDirect3DSurface9* back = nullptr;
        D3DSURFACE_DESC desc{};
        if (!params.Windowed) {
            CantConvert(core::kSdrHdrReasonFullscreen);
        } else if (FAILED(chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back)) || FAILED(back->GetDesc(&desc))) {
            Done(false);
        } else if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8) {
            CantConvert(core::kSdrHdrReasonFormat);
        } else {
            Done(Show9(device, back, desc, window ? window : params.hDeviceWindow));
        }
        SafeRelease(back);
    }
    SafeRelease(chain);
    SafeRelease(held);
}

void PresentOpenGl(HWND window) {
    if (!Start(window, L"opengl32.dll")) return;
    RECT client{};
    if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return;   // Minimized.
    if (!gl::Usable()) { CantConvert(core::kSdrHdrReasonFormat); return; }
    Done(gl::Show(window, static_cast<UINT>(client.right), static_cast<UINT>(client.bottom)));
}

ULONG D3D9Refs(IUnknown* device) { return device && g_device9 == device ? g_refs9.load() : 0; }

void ForgetD3D9(IUnknown* device) {
    if (!device || g_device9 != device) return;
    AcquireSRWLockExclusive(&g_lock9);
    if (g_grab9.device == device) Free9Locked();
    ReleaseSRWLockExclusive(&g_lock9);
}

} // namespace flatline::sdrhdr::screen
