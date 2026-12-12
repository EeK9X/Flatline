// The app's UI font: Segoe UI Variable Text where installed (Windows 11), else Segoe UI.
#pragma once
#include <windows.h>

inline const wchar_t* UiFace() {
    static const wchar_t* face = [] {
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(lf.lfFaceName, L"Segoe UI Variable Text");
        bool found = false;
        HDC dc = GetDC(nullptr);
        EnumFontFamiliesExW(
            dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *reinterpret_cast<bool*>(p) = true; return 0; },
            reinterpret_cast<LPARAM>(&found), 0);
        ReleaseDC(nullptr, dc);
        return found ? L"Segoe UI Variable Text" : L"Segoe UI";
    }();
    return face;
}
