// The motion test pattern's drawing, one class per graphics API (1.25).
//
// Every renderer draws the same pattern of solid boxes with clears only (no
// shaders), so what reaches the screen beyond it is FlatlinePacer.dll's work.
// The graphics DLLs are loaded at run time: Flatline.exe links none of them.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace flatline::motiontest {

// Windows' own copy, never one beside Flatline.exe.
inline HMODULE LoadSystemDll(const wchar_t* dll) { return LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); }

struct Color { float r, g, b; };
struct Layer { Color color; std::vector<RECT> rects; };

constexpr Color kBackground{0.16f, 0.16f, 0.17f};
constexpr Color kWhite{1.0f, 1.0f, 1.0f};
constexpr Color kBlack{0.0f, 0.0f, 0.0f};
constexpr Color kAccent{0.24f, 0.62f, 1.0f};
constexpr Color kDim{0.34f, 0.34f, 0.36f};

class Renderer {
public:
    virtual ~Renderer();
    // Draws the background, then each layer's boxes.
    virtual bool Draw(const std::vector<Layer>& layers) = 0;
    // Shows the frame: interval 1 waits for the next refresh, 2 for the second.
    // Returns 0, or the API's error code.
    virtual long Present(int interval) = 0;
    // Text: a GDI device context over `area` of the frame just drawn (nullptr
    // when the renderer can't), put on the frame by EndText.
    virtual HDC BeginText(const RECT& area);
    virtual void EndText();
    // Self-test: what a game does on alt-tab or a mode change (Direct3D 9
    // Reset; nothing elsewhere). Returns 0, or the API's error code.
    virtual long ResetDevice() { return 0; }
    // Self-test, Direct3D 9: the device waits for the refresh.
    virtual bool WaitsForRefresh() { return false; }
    // Self-test: extra "key=value" lines about the run (renderer specific).
    virtual std::wstring Details() { return {}; }
    // The MotionApi number FlatlinePacer.dll reports for this renderer.
    uint32_t motionApi = 0;
    const wchar_t* name = L"";
    std::wstring error;
    // The API has shaders here (OpenGL 2.0 or later): the CRT beam can run.
    bool shaders = true;
    // Load-based cap self-test: OpenGL blends each box over the last. Cleared boxes that
    // cover each other cost a driver nothing: it draws only the last.
    bool blend = false;
    // DXGI only: presents with DO_NOT_WAIT, and sends a refused frame again, as some games do (2.23).
    bool noWait = false;
    int refused = 0;   // How often it was.
    int remade = 0;    // Vulkan: new swap chains, because a present asked for one.

protected:
    // Renderers without GDI surfaces: puts the text strip (top-down BGRA rows) on the frame.
    virtual void PutText(const uint8_t* bgra, int x, int y, int w, int h) { (void)bgra; (void)x; (void)y; (void)w; (void)h; }

private:
    HDC textDc_ = nullptr;
    HBITMAP textBitmap_ = nullptr;
    HGDIOBJ textOld_ = nullptr;
    void* textBits_ = nullptr;
    RECT textArea_{};
    int textW_ = 0, textH_ = 0;
};

// Self-test: what the last Direct3D 9 device's final Release returned (0:
// nothing kept it alive), -1 before one was released.
long LastDeviceRelease();

// Each returns nullptr and says why in `error` when the API can't start here.
// A game with V-SYNC on, one with it off that makes a new swap chain when a present says it should, or one that names the
// mode with each present and could name another (VK_EXT_swapchain_maintenance1, as DXVK does).
enum class VkGame { VSync, Tearing, TearingNamed };
std::unique_ptr<Renderer> MakeVulkan(HWND window, int width, int height, std::wstring& error, VkGame game = VkGame::VSync);
// vsync false: like a game with V-SYNC off (FlatlinePacer.dll turns it on for motion clarity).
std::unique_ptr<Renderer> MakeD3D9(HWND window, int width, int height, bool ex, bool vsync, std::wstring& error, bool fullscreen = false);
std::unique_ptr<Renderer> MakeOpenGl(HWND window, int width, int height, std::wstring& error);

} // namespace flatline::motiontest
