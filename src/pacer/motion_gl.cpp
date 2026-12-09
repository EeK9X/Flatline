// FlatlinePacer.dll: motion clarity for OpenGL (see motion_gl.h).
//
// Every OpenGL function is looked up at run time (the DLL links only kernel32
// and user32), so the few types and constants used are declared here.

#include "pacer/motion_gl.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "core/motion.h"
#include "pacer/motion_loop.h"

namespace flatline::motion::gl {
namespace {

namespace core = spikebuster::core;

using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLfloat = float;
using GLbitfield = unsigned int;
using GLchar = char;
using GLboolean = unsigned char;
using GLsync = struct __GLsync*;
using GLuint64 = uint64_t;

constexpr GLenum GL_NO_ERROR_ = 0;
constexpr GLenum GL_TEXTURE_2D_ = 0x0DE1;
constexpr GLenum GL_TEXTURE0_ = 0x84C0;
constexpr GLenum GL_TEXTURE_MIN_FILTER_ = 0x2801;
constexpr GLenum GL_TEXTURE_MAG_FILTER_ = 0x2800;
constexpr GLenum GL_TEXTURE_WRAP_S_ = 0x2802;
constexpr GLenum GL_TEXTURE_WRAP_T_ = 0x2803;
constexpr GLint GL_NEAREST_ = 0x2600;
constexpr GLint GL_CLAMP_TO_EDGE_ = 0x812F;
constexpr GLenum GL_RGBA_ = 0x1908;
constexpr GLenum GL_BGRA_ = 0x80E1;
constexpr GLenum GL_RGBA8_ = 0x8058;
constexpr GLenum GL_RGB10_A2_ = 0x8059;
constexpr GLenum GL_UNSIGNED_BYTE_ = 0x1401;
constexpr GLenum GL_BACK_ = 0x0405;
constexpr GLenum GL_COLOR_BUFFER_BIT_ = 0x4000;
constexpr GLenum GL_TRIANGLES_ = 0x0004;
constexpr GLenum GL_VERTEX_SHADER_ = 0x8B31;
constexpr GLenum GL_FRAGMENT_SHADER_ = 0x8B30;
constexpr GLenum GL_COMPILE_STATUS_ = 0x8B81;
constexpr GLenum GL_LINK_STATUS_ = 0x8B82;
constexpr GLenum GL_SAMPLE_BUFFERS_ = 0x80A8;
constexpr GLenum GL_SCISSOR_TEST_ = 0x0C11;
constexpr GLenum GL_PACK_ALIGNMENT_ = 0x0D05;
constexpr GLenum GL_SYNC_GPU_COMMANDS_COMPLETE_ = 0x9117;
constexpr GLuint64 GL_TIMEOUT_IGNORED_ = 0xFFFFFFFFFFFFFFFFull;
// WGL_ARB_create_context and WGL_ARB_pixel_format.
constexpr int WGL_CONTEXT_PROFILE_MASK_ARB_ = 0x9126;
constexpr int WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB_ = 0x0002;
constexpr int WGL_PIXEL_TYPE_ARB_ = 0x2013;
constexpr int WGL_TYPE_RGBA_FLOAT_ARB_ = 0x21A0;

// opengl32.dll's own exports (OpenGL 1.1 and WGL).
#define FLATLINE_GL_EXPORTS(X) \
    X(wglCreateContext, HGLRC(WINAPI*)(HDC)) X(wglDeleteContext, BOOL(WINAPI*)(HGLRC)) X(wglMakeCurrent, BOOL(WINAPI*)(HDC, HGLRC)) \
    X(wglGetCurrentContext, HGLRC(WINAPI*)()) X(wglGetCurrentDC, HDC(WINAPI*)()) X(wglGetProcAddress, PROC(WINAPI*)(LPCSTR)) \
    X(glGetError, GLenum(WINAPI*)()) X(glGetIntegerv, void(WINAPI*)(GLenum, GLint*)) X(glViewport, void(WINAPI*)(GLint, GLint, GLsizei, GLsizei)) \
    X(glDisable, void(WINAPI*)(GLenum)) X(glClearColor, void(WINAPI*)(GLfloat, GLfloat, GLfloat, GLfloat)) X(glClear, void(WINAPI*)(GLbitfield)) \
    X(glGenTextures, void(WINAPI*)(GLsizei, GLuint*)) X(glDeleteTextures, void(WINAPI*)(GLsizei, const GLuint*)) \
    X(glBindTexture, void(WINAPI*)(GLenum, GLuint)) X(glTexParameteri, void(WINAPI*)(GLenum, GLenum, GLint)) \
    X(glTexImage2D, void(WINAPI*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(glCopyTexSubImage2D, void(WINAPI*)(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)) \
    X(glReadBuffer, void(WINAPI*)(GLenum)) X(glDrawBuffer, void(WINAPI*)(GLenum)) X(glPixelStorei, void(WINAPI*)(GLenum, GLint)) \
    X(glReadPixels, void(WINAPI*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) X(glFlush, void(WINAPI*)()) \
    X(glBegin, void(WINAPI*)(GLenum)) X(glEnd, void(WINAPI*)()) X(glVertex2f, void(WINAPI*)(GLfloat, GLfloat))

// From wglGetProcAddress, with Flatline's context current.
#define FLATLINE_GL_EXTENSIONS(X) \
    X(glCreateShader, GLuint(WINAPI*)(GLenum)) X(glShaderSource, void(WINAPI*)(GLuint, GLsizei, const GLchar* const*, const GLint*)) \
    X(glCompileShader, void(WINAPI*)(GLuint)) X(glGetShaderiv, void(WINAPI*)(GLuint, GLenum, GLint*)) X(glDeleteShader, void(WINAPI*)(GLuint)) \
    X(glCreateProgram, GLuint(WINAPI*)()) X(glAttachShader, void(WINAPI*)(GLuint, GLuint)) X(glLinkProgram, void(WINAPI*)(GLuint)) \
    X(glGetProgramiv, void(WINAPI*)(GLuint, GLenum, GLint*)) X(glDeleteProgram, void(WINAPI*)(GLuint)) X(glUseProgram, void(WINAPI*)(GLuint)) \
    X(glGetUniformLocation, GLint(WINAPI*)(GLuint, const GLchar*)) X(glUniform1i, void(WINAPI*)(GLint, GLint)) \
    X(glUniform4fv, void(WINAPI*)(GLint, GLsizei, const GLfloat*)) X(glActiveTexture, void(WINAPI*)(GLenum))

// Optional: sync objects (OpenGL 3.2), swap interval, context attributes, pixel format attributes.
#define FLATLINE_GL_OPTIONAL(X) \
    X(glFenceSync, GLsync(WINAPI*)(GLenum, GLbitfield)) X(glWaitSync, void(WINAPI*)(GLsync, GLbitfield, GLuint64)) \
    X(glDeleteSync, void(WINAPI*)(GLsync)) X(wglSwapIntervalEXT, BOOL(WINAPI*)(int)) \
    X(wglCreateContextAttribsARB, HGLRC(WINAPI*)(HDC, HGLRC, const int*)) \
    X(wglGetPixelFormatAttribivARB, BOOL(WINAPI*)(HDC, int, int, UINT, const int*, int*))

template <class T> using Id = T;

struct Functions {
#define FLATLINE_MEMBER(name, type) Id<type> name = nullptr;
    FLATLINE_GL_EXPORTS(FLATLINE_MEMBER)
    FLATLINE_GL_EXTENSIONS(FLATLINE_MEMBER)
    FLATLINE_GL_OPTIONAL(FLATLINE_MEMBER)
#undef FLATLINE_MEMBER
};

Functions g_gl;
bool g_exportsLoaded = false;

bool LoadExports() {
    if (g_exportsLoaded) return true;
    HMODULE module = GetModuleHandleW(L"opengl32.dll");
    if (!module) return false;
    bool ok = true;
#define FLATLINE_LOAD(name, type) g_gl.name = reinterpret_cast<Id<type>>(reinterpret_cast<void*>(GetProcAddress(module, #name))); ok = ok && g_gl.name;
    FLATLINE_GL_EXPORTS(FLATLINE_LOAD)
#undef FLATLINE_LOAD
    g_exportsLoaded = ok;
    return ok;
}

// wglGetProcAddress, with the opengl32 export as a fallback (OpenGL 1.1 names).
template <class T> T Proc(const char* name) {
    PROC p = g_gl.wglGetProcAddress(name);
    const auto value = reinterpret_cast<intptr_t>(p);
    if (value == 0 || value == 1 || value == 2 || value == 3 || value == -1) return nullptr;   // Some drivers return small numbers for "missing".
    return reinterpret_cast<T>(reinterpret_cast<void*>(p));
}

// The shader of motion_shader.h for GLSL 1.20 (OpenGL 2.1 and later): the same
// math (Blur Busters' CRT beam simulator formula, MIT; see motion_shader.h).
// OpenGL counts rows from the bottom; the beam runs from the top.
constexpr const char kVertexShader[] = R"GLSL(#version 120
void main() { gl_Position = gl_Vertex; }
)GLSL";

constexpr const char kFragmentShader[] = R"GLSL(#version 120
uniform vec4 P0;   // ratio, windowStart, gain, gamma
uniform vec4 P1;   // encoding, peakScale, splitX, scan (core::MotionShaderScan)
uniform vec4 P2;   // srgbView, boost, hold, phase (1.34)
uniform vec4 Size; // width, height, 1/width, 1/height
uniform sampler2D frame0;
uniform sampler2D frame1;
uniform sampler2D frame2;

// 1.52 sharper rolling scan: Timothy Lottes' anti scan-and-hold row timing
// (RBF/BF2, (c) 2024 Timothy Lottes & Mark Rejhon, MIT, third_party/lottes-rbf).
// `sharp` 1 moves each row's start quickly past the middle of a refresh.
float Sharpen(float s, float sharp) {
    float q = fract(s);
    float q2 = q * q, r = 1.0 - q, r2 = r * r;
    float q8 = q2 * q2 * q2 * q2, r8 = r2 * r2 * r2 * r2;
    return floor(s) + mix(q, q8 / (q8 + r8), sharp);
}

vec3 Decode(vec3 v) { return pow(clamp(v, 0.0, 1.0), vec3(P0.w)); }
vec3 Encode(vec3 n) { return pow(clamp(n, 0.0, 1.0), vec3(1.0 / P0.w)); }
vec3 Overlap(vec3 start, vec3 end, float a, float b) { return max(vec3(0.0), min(end, vec3(b)) - max(start, vec3(a))); }
// One frame's light in this refresh from `start` on (1.49: `keep` 1 keeps the
// colors together, core::BeamLightRgb).
vec3 Spread(vec3 L, float start, float a, float b, float keep) {
    vec3 own = Overlap(vec3(start), vec3(start) + L, a, b);
    float m = max(L.r, max(L.g, L.b));
    float share = max(0.0, min(start + m, b) - max(start, a)) / max(m, 1e-6);
    return mix(own, L * share, keep);
}

void main() {
    vec2 pixel = floor(gl_FragCoord.xy) + 0.5;
    vec2 uv = pixel * Size.zw;
    float ratio = P0.x, a = P0.y, gain = P0.z;
    vec3 c0 = texture2D(frame0, uv).rgb;
    float k = ratio * gain;
    float rolling = clamp((mod(P1.w + 0.01, 2.0) - 0.5) * 8.0, 0.0, 1.0);   // 1 for scan 1 and 3.
    float keep = clamp((mod(P1.w + 0.01, 4.0) - 1.5) * 8.0, 0.0, 1.0);   // 1 for scan 2, 3 and 7.
    float sharp = clamp((P1.w - 3.5) * 8.0, 0.0, 1.0);   // 1.52: 1 for scan 7.
    float s = rolling * ((Size.y - pixel.y) * Size.w) * ratio;
    float b = a + 1.0;
    float o = fract(a);   // 1.52: the refresh grid's offset from this frame's start (fractional ratios).
    vec3 L0 = Decode(c0) * P2.y * k;
    vec3 L1 = Decode(texture2D(frame1, uv).rgb) * k;
    vec3 L2 = Decode(texture2D(frame2, uv).rgb) * k;
    vec3 light = Spread(L0, Sharpen(s - o, sharp) + o + P2.w, a, b, keep) + Spread(L1, Sharpen(s - ratio - o, sharp) + o + P2.w, a, b, keep)
                 + Spread(L2, Sharpen(s - 2.0 * ratio - o, sharp) + o + P2.w, a, b, keep);
    light = max(light, Decode(c0) * P2.z * clamp((a - 0.5) * 8.0, 0.0, 1.0));
    light = mix(light, Decode(c0) * gain, clamp((P1.z - pixel.x) * 8.0, 0.0, 1.0));
    gl_FragColor = vec4(Encode(light), 1.0);
}
)GLSL";

// ---------------------------------------------------------------------------
// The engine: a motion Target on one window's OpenGL drawable.
// ---------------------------------------------------------------------------

class Engine final : public Target {
public:
    explicit Engine(HWND window) { this->window = window; }
    ~Engine() override { Destroy(); }

    bool Init(HDC dc) {
        api = core::kMotionApiOpenGl;
        dc_ = dc;
        const int pixelFormat = GetPixelFormatFn() ? GetPixelFormatFn()(dc) : 0;
        if (pixelFormat <= 0) return Unsupported(core::kMotionErrorFormat);
        format = static_cast<uint32_t>(pixelFormat);
        PIXELFORMATDESCRIPTOR pfd{};
        if (!DescribePixelFormatFn() || !DescribePixelFormatFn()(dc, pixelFormat, sizeof(pfd), &pfd)) return Unsupported(core::kMotionErrorFormat);
        if (!(pfd.dwFlags & PFD_DOUBLEBUFFER) || pfd.iPixelType != PFD_TYPE_RGBA || pfd.cColorBits < 15) return Unsupported(core::kMotionErrorFormat);
        tenBit_ = pfd.cRedBits >= 10;
        // The game's context, shared with Flatline's so the GPU can wait for its frame.
        HGLRC game = g_gl.wglGetCurrentContext();
        HDC gameDc = g_gl.wglGetCurrentDC();
        if (game) {
            g_gl.wglCreateContextAttribsARB = Proc<decltype(g_gl.wglCreateContextAttribsARB)>("wglCreateContextAttribsARB");
            g_gl.wglGetPixelFormatAttribivARB = Proc<decltype(g_gl.wglGetPixelFormatAttribivARB)>("wglGetPixelFormatAttribivARB");
            if (g_gl.wglGetPixelFormatAttribivARB) {
                const int attribute = WGL_PIXEL_TYPE_ARB_;
                int type = 0;
                if (g_gl.wglGetPixelFormatAttribivARB(dc, pixelFormat, 0, 1, &attribute, &type) && type == WGL_TYPE_RGBA_FLOAT_ARB_)
                    return Unsupported(core::kMotionErrorFormat);   // HDR (floating point) OpenGL: not handled.
            }
            if (g_gl.wglCreateContextAttribsARB) {
                const int attributes[]{WGL_CONTEXT_PROFILE_MASK_ARB_, WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB_, 0};
                context_ = g_gl.wglCreateContextAttribsARB(dc, game, attributes);
                shared_ = context_ != nullptr;
            }
        }
        if (!context_) context_ = g_gl.wglCreateContext(dc);
        if (!context_) return Fail(static_cast<int32_t>(GetLastError()));
        if (!g_gl.wglMakeCurrent(dc, context_)) { const int32_t e = static_cast<int32_t>(GetLastError()); Restore(gameDc, game); return Fail(e); }
        bool extensions = true;
#define FLATLINE_LOAD(name, type) g_gl.name = Proc<Id<type>>(#name); extensions = extensions && g_gl.name;
        FLATLINE_GL_EXTENSIONS(FLATLINE_LOAD)
#undef FLATLINE_LOAD
        g_gl.glFenceSync = Proc<decltype(g_gl.glFenceSync)>("glFenceSync");
        g_gl.glWaitSync = Proc<decltype(g_gl.glWaitSync)>("glWaitSync");
        g_gl.glDeleteSync = Proc<decltype(g_gl.glDeleteSync)>("glDeleteSync");
        g_gl.wglSwapIntervalEXT = Proc<decltype(g_gl.wglSwapIntervalEXT)>("wglSwapIntervalEXT");
        fences_ = shared_ && g_gl.glFenceSync && g_gl.glWaitSync && g_gl.glDeleteSync;
        // Every refresh waits for V-SYNC (Flatline presents them all from this context).
        if (g_gl.wglSwapIntervalEXT) g_gl.wglSwapIntervalEXT(1);
        GLint samples = 0;
        g_gl.glGetIntegerv(GL_SAMPLE_BUFFERS_, &samples);
        canDraw_ = extensions && samples == 0 && InitDraw();
        if (!extensions) drawError_ = core::kMotionErrorFormat;
        else if (samples) drawError_ = core::kMotionErrorFormat;   // Multisampled window: can't be copied.
        Restore(gameDc, game);
        return true;
    }

    void SetCall(HDC dc, SwapBuffersFn swap) { dc_ = dc; swap_ = swap; }
    BOOL result = TRUE;

    bool CanDraw() override {
        if (!canDraw_ && !error) { error = drawError_; errorUnsupported = true; }
        return canDraw_;
    }

    bool Begin(int index) override {
        if (index > 0) return switched_;
        // The game's frame is done on the GPU before Flatline reads it.
        gameContext_ = g_gl.wglGetCurrentContext();
        gameDc_ = g_gl.wglGetCurrentDC();
        GLsync fence = nullptr;
        if (fences_ && gameContext_) fence = g_gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE_, 0);
        if (!g_gl.wglMakeCurrent(dc_, context_)) { error = static_cast<int32_t>(GetLastError()); errorUnsupported = false; return false; }
        switched_ = true;
        // Some drivers keep the swap interval with the window, where the game may have set 0.
        if (g_gl.wglSwapIntervalEXT) g_gl.wglSwapIntervalEXT(1);
        if (fence) { g_gl.glWaitSync(fence, 0, GL_TIMEOUT_IGNORED_); g_gl.glDeleteSync(fence); }
        // The window's size is the back buffer's.
        RECT client{};
        GetClientRect(window, &client);
        const uint32_t w = static_cast<uint32_t>(std::max<LONG>(1, client.right - client.left));
        const uint32_t h = static_cast<uint32_t>(std::max<LONG>(1, client.bottom - client.top));
        if (w != width || h != height) {
            width = w;
            height = h;
            if (canDraw_) SizeRing();
        }
        return true;
    }

    void CopyFrame(int slot) override {
        if (!canDraw_) return;
        g_gl.glReadBuffer(GL_BACK_);
        g_gl.glActiveTexture(GL_TEXTURE0_);
        g_gl.glBindTexture(GL_TEXTURE_2D_, ring_[slot]);
        g_gl.glCopyTexSubImage2D(GL_TEXTURE_2D_, 0, 0, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
    }

    void Draw(const Params& params, const int slots[3]) override {
        if (!canDraw_) return;
        g_gl.glDrawBuffer(GL_BACK_);
        g_gl.glViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        g_gl.glUseProgram(program_);
        const float p[16]{params.ratio, params.windowStart, params.gain, params.gamma,
                          params.encoding, params.peakScale, params.splitX, params.scan,
                          params.srgbView, params.boost, params.hold, params.phase,
                          static_cast<float>(width), static_cast<float>(height), 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
        for (int i = 0; i < 4; ++i) g_gl.glUniform4fv(uniforms_[i], 1, p + i * 4);
        for (int i = 0; i < 3; ++i) {
            g_gl.glActiveTexture(GL_TEXTURE0_ + static_cast<GLenum>(i));
            g_gl.glBindTexture(GL_TEXTURE_2D_, ring_[slots[i]]);
        }
        // One triangle over the whole window.
        g_gl.glBegin(GL_TRIANGLES_);
        g_gl.glVertex2f(-1.0f, -1.0f);
        g_gl.glVertex2f(3.0f, -1.0f);
        g_gl.glVertex2f(-1.0f, 3.0f);
        g_gl.glEnd();
        g_gl.glUseProgram(0);
        g_gl.glActiveTexture(GL_TEXTURE0_);
    }

    void Clear() override {
        g_gl.glDrawBuffer(GL_BACK_);
        g_gl.glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        g_gl.glClear(GL_COLOR_BUFFER_BIT_);
    }

    void CaptureRefresh(const wchar_t* path) override {
        if (!path || tenBit_) return;
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        g_gl.glReadBuffer(GL_BACK_);
        g_gl.glPixelStorei(GL_PACK_ALIGNMENT_, 4);
        g_gl.glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_BGRA_, GL_UNSIGNED_BYTE_, pixels.data());
        WriteBmp(path, pixels.data(), width * 4, width, height, true, true);
    }

    bool Present(int index) override {
        (void)index;
        result = swap_(dc_);
        return result != FALSE;
    }

    void EndFrame() override {
        if (!switched_) return;
        switched_ = false;
        Restore(gameDc_, gameContext_);
    }

    void PassThrough() override { result = swap_(dc_); }

    HDC Dc() const { return dc_; }

private:
    using DescribeFn = int(WINAPI*)(HDC, int, UINT, LPPIXELFORMATDESCRIPTOR);
    using GetFormatFn = int(WINAPI*)(HDC);
    static DescribeFn DescribePixelFormatFn() {
        static DescribeFn fn = reinterpret_cast<DescribeFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "DescribePixelFormat")));
        return fn;
    }
    static GetFormatFn GetPixelFormatFn() {
        static GetFormatFn fn = reinterpret_cast<GetFormatFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "GetPixelFormat")));
        return fn;
    }

    bool Fail(int32_t code) { error = code; errorUnsupported = false; return false; }
    bool Unsupported(int32_t code) { error = code; errorUnsupported = true; return false; }

    static void Restore(HDC dc, HGLRC context) {
        if (context) g_gl.wglMakeCurrent(dc, context);
        else g_gl.wglMakeCurrent(nullptr, nullptr);
    }

    GLuint CompileShader(GLenum type, const char* source) {
        const GLuint shader = g_gl.glCreateShader(type);
        if (!shader) return 0;
        g_gl.glShaderSource(shader, 1, &source, nullptr);
        g_gl.glCompileShader(shader);
        GLint ok = 0;
        g_gl.glGetShaderiv(shader, GL_COMPILE_STATUS_, &ok);
        if (!ok) { g_gl.glDeleteShader(shader); return 0; }
        return shader;
    }

    bool InitDraw() {
        drawError_ = core::kMotionErrorFormat;
        const GLuint vs = CompileShader(GL_VERTEX_SHADER_, kVertexShader);
        const GLuint fs = CompileShader(GL_FRAGMENT_SHADER_, kFragmentShader);
        if (!vs || !fs) {
            if (vs) g_gl.glDeleteShader(vs);
            if (fs) g_gl.glDeleteShader(fs);
            return false;
        }
        program_ = g_gl.glCreateProgram();
        g_gl.glAttachShader(program_, vs);
        g_gl.glAttachShader(program_, fs);
        g_gl.glLinkProgram(program_);
        g_gl.glDeleteShader(vs);
        g_gl.glDeleteShader(fs);
        GLint linked = 0;
        g_gl.glGetProgramiv(program_, GL_LINK_STATUS_, &linked);
        if (!linked) return false;
        const char* names[4]{"P0", "P1", "P2", "Size"};
        for (int i = 0; i < 4; ++i) uniforms_[i] = g_gl.glGetUniformLocation(program_, names[i]);
        g_gl.glUseProgram(program_);
        g_gl.glUniform1i(g_gl.glGetUniformLocation(program_, "frame0"), 0);
        g_gl.glUniform1i(g_gl.glGetUniformLocation(program_, "frame1"), 1);
        g_gl.glUniform1i(g_gl.glGetUniformLocation(program_, "frame2"), 2);
        g_gl.glUseProgram(0);
        g_gl.glGenTextures(3, ring_);
        for (GLuint texture : ring_) {
            g_gl.glBindTexture(GL_TEXTURE_2D_, texture);
            g_gl.glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MIN_FILTER_, GL_NEAREST_);
            g_gl.glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_MAG_FILTER_, GL_NEAREST_);
            g_gl.glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_S_, GL_CLAMP_TO_EDGE_);
            g_gl.glTexParameteri(GL_TEXTURE_2D_, GL_TEXTURE_WRAP_T_, GL_CLAMP_TO_EDGE_);
        }
        g_gl.glBindTexture(GL_TEXTURE_2D_, 0);
        g_gl.glDisable(GL_SCISSOR_TEST_);
        return g_gl.glGetError() == GL_NO_ERROR_;
    }

    void SizeRing() {
        for (GLuint texture : ring_) {
            g_gl.glBindTexture(GL_TEXTURE_2D_, texture);
            g_gl.glTexImage2D(GL_TEXTURE_2D_, 0, static_cast<GLint>(tenBit_ ? GL_RGB10_A2_ : GL_RGBA8_), static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
                              GL_RGBA_, GL_UNSIGNED_BYTE_, nullptr);
        }
        g_gl.glBindTexture(GL_TEXTURE_2D_, 0);
    }

    void Destroy() {
        if (!context_) return;
        // Flatline's objects live in the game's share group: delete them from Flatline's context.
        HGLRC game = g_gl.wglGetCurrentContext();
        HDC gameDc = g_gl.wglGetCurrentDC();
        HDC dc = IsWindow(window) ? GetDC(window) : nullptr;
        if (dc && g_gl.wglMakeCurrent(dc, context_)) {
            if (program_) g_gl.glDeleteProgram(program_);
            if (ring_[0]) g_gl.glDeleteTextures(3, ring_);
            Restore(gameDc, game);
        }
        if (dc) ReleaseDC(window, dc);
        g_gl.wglDeleteContext(context_);
        context_ = nullptr;
    }

    HDC dc_ = nullptr;
    HGLRC context_ = nullptr;
    bool shared_ = false;
    bool fences_ = false;
    bool canDraw_ = false;
    bool tenBit_ = false;
    bool switched_ = false;
    int32_t drawError_ = 0;
    GLuint program_ = 0;
    GLint uniforms_[4]{-1, -1, -1, -1};
    GLuint ring_[3]{};
    HGLRC gameContext_ = nullptr;
    HDC gameDc_ = nullptr;
    SwapBuffersFn swap_ = nullptr;
};

Engine* g_engine = nullptr;
HWND g_engineWindow = nullptr;

void DestroyEngine() {
    delete g_engine;
    g_engine = nullptr;
}

} // namespace

bool Present(HDC dc, SwapBuffersFn swap, BOOL& result) {
    if (!Enabled()) {
        if (g_engine || g_engineWindow) { DestroyEngine(); g_engineWindow = nullptr; Reset(); }
        return false;
    }
    if (!LoadExports()) { NoteUnsupported(core::kMotionApiOpenGl, core::kMotionErrorFormat); return false; }
    HWND window = WindowFromDC(dc);
    if (!window) return false;   // A pbuffer or memory DC: not a window the game shows.
    void* key = window;
    if (g_engineWindow != window) {
        DestroyEngine();
        g_engineWindow = window;
    }
    if (Failed(key)) { if (g_engine) DestroyEngine(); return false; }
    if (!g_engine) {
        auto* engine = new Engine(window);
        if (!engine->Init(dc)) {
            Fail(key, core::kMotionApiOpenGl, engine->error, engine->errorUnsupported);
            delete engine;
            return false;
        }
        g_engine = engine;
    }
    g_engine->SetCall(dc, swap);
    if (!RunFrame(key, *g_engine)) {
        if (Failed(key)) DestroyEngine();
        return false;
    }
    result = g_engine->result;
    return true;
}

} // namespace flatline::motion::gl
