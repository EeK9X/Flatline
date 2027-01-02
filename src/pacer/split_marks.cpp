// See split_marks.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "pacer/split_marks.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace flatline::motion {
namespace {

int Scaled(int height, double at720) { return std::max(1, static_cast<int>(std::lround(at720 * height / 720.0))); }

uint32_t Premultiplied(double gray, double alpha) {
    const auto c = static_cast<uint32_t>(std::lround(std::clamp(gray * alpha, 0.0, 1.0) * 255)), a = static_cast<uint32_t>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255));
    return a << 24 | c << 16 | c << 8 | c;
}

// gdi32, loaded at run time: the DLL itself imports kernel32 and user32 only. Every process with user32 has it.
struct Gdi {
    HMODULE dll = LoadLibraryExW(L"gdi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class F> void Load(F& function, const char* name) {
        function = dll ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(dll, name))) : nullptr;
        ok = ok && function;
    }
    bool ok = true;
    decltype(&::CreateCompatibleDC) createDc;
    decltype(&::DeleteDC) deleteDc;
    decltype(&::CreateDIBSection) createDib;
    decltype(&::CreateFontW) createFont;
    decltype(&::SelectObject) select;
    decltype(&::DeleteObject) deleteObject;
    decltype(&::SetTextColor) textColor;
    decltype(&::SetBkMode) backMode;
    decltype(&::GetTextFaceW) textFace;
    decltype(&::GdiFlush) flush;
    Gdi() {
        Load(createDc, "CreateCompatibleDC"); Load(deleteDc, "DeleteDC"); Load(createDib, "CreateDIBSection"); Load(createFont, "CreateFontW");
        Load(select, "SelectObject"); Load(deleteObject, "DeleteObject"); Load(textColor, "SetTextColor"); Load(backMode, "SetBkMode");
        Load(textFace, "GetTextFaceW"); Load(flush, "GdiFlush");
    }
    ~Gdi() { if (dll) FreeLibrary(dll); }
    Gdi(const Gdi&) = delete;
    Gdi& operator=(const Gdi&) = delete;
};

constexpr UINT kOneLine = DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP;

// The app's own font, else the one before it.
HFONT LabelFont(const Gdi& gdi, HDC dc, int pixels) {
    for (const wchar_t* name : {L"Segoe UI Variable Text", L"Segoe UI"}) {
        HFONT font = gdi.createFont(-pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, name);
        if (!font) return nullptr;
        wchar_t got[LF_FACESIZE]{};
        HGDIOBJ old = gdi.select(dc, font);
        gdi.textFace(dc, LF_FACESIZE, got);
        gdi.select(dc, old);
        if (_wcsicmp(got, name) == 0 || name[8] == 0) return font;   // "Segoe UI": whatever Windows gives for it.
        gdi.deleteObject(font);
    }
    return nullptr;
}

} // namespace

MarkPicture SplitLine(int height) {
    const int edge = Scaled(height, 0.5), line = Scaled(height, 1);
    MarkPicture out{line + 2 * edge, height, {}};
    out.pixels.reserve(static_cast<size_t>(out.width) * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < out.width; ++x) out.pixels.push_back(x >= edge && x < edge + line ? Premultiplied(1, 1) : Premultiplied(0, 0.55));
    return out;
}

int SplitLabelsTop(int height, int labelsHeight) { return height - labelsHeight - Scaled(height, 16); }

MarkPicture SplitLabels(int height, const wchar_t* left, const wchar_t* right) {
    const Gdi gdi;
    if (!gdi.ok) return {};
    HDC dc = gdi.createDc(nullptr);
    if (!dc) return {};
    MarkPicture out;
    if (HFONT font = LabelFont(gdi, dc, Scaled(height, 14))) {
        HGDIOBJ oldFont = gdi.select(dc, font);
        RECT l{}, r{};
        DrawTextW(dc, left, -1, &l, kOneLine | DT_CALCRECT);
        DrawTextW(dc, right, -1, &r, kOneLine | DT_CALCRECT);
        const int padX = Scaled(height, 10), gap = Scaled(height, 12), high = Scaled(height, 28);
        const int chipL = l.right + 2 * padX, chipR = r.right + 2 * padX, half = gap + std::max(chipL, chipR);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = 2 * half;
        info.bmiHeader.biHeight = -high;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        if (HBITMAP bitmap = gdi.createDib(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0); bitmap && bits) {
            HGDIOBJ oldBitmap = gdi.select(dc, bitmap);
            gdi.textColor(dc, RGB(255, 255, 255));
            gdi.backMode(dc, TRANSPARENT);
            RECT atL{half - gap - chipL, 0, half - gap, high}, atR{half + gap, 0, half + gap + chipR, high};
            DrawTextW(dc, left, -1, &atL, kOneLine | DT_CENTER | DT_VCENTER);
            DrawTextW(dc, right, -1, &atR, kOneLine | DT_CENTER | DT_VCENTER);
            gdi.flush();
            // White on black so far: each pixel's brightness is how much of it the text covers.
            out = {2 * half, high, {}};
            out.pixels.resize(static_cast<size_t>(out.width) * high);
            const auto* text = static_cast<const uint32_t*>(bits);
            const double radius = Scaled(height, 4);
            for (int y = 0; y < high; ++y) {
                for (int x = 0; x < out.width; ++x) {
                    const RECT& chip = x < half ? atL : atR;
                    // Distance past the corner's circle: a soft edge one pixel wide.
                    const double dx = std::max({chip.left + radius - (x + 0.5), x + 0.5 - (chip.right - radius), 0.0}), dy = std::max({radius - (y + 0.5), y + 0.5 - (high - radius), 0.0});
                    const double chipAlpha = 0.86 * std::clamp(radius + 0.5 - std::sqrt(dx * dx + dy * dy), 0.0, 1.0);
                    const size_t at = static_cast<size_t>(y) * out.width + x;
                    const double ink = (text[at] >> 8 & 0xFF) / 255.0, alpha = ink + chipAlpha * (1 - ink);
                    if (alpha > 0) out.pixels[at] = Premultiplied((ink * 0.95 + chipAlpha * (1 - ink) * 0.08) / alpha, alpha);
                }
            }
            gdi.select(dc, oldBitmap);
            gdi.deleteObject(bitmap);
        }
        gdi.select(dc, oldFont);
        gdi.deleteObject(font);
    }
    gdi.deleteDc(dc);
    return out;
}

} // namespace flatline::motion
