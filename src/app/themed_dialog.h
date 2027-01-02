// Flatline's own message dialogs (1.19): drawn by the app so they follow its theme
// (dark title bar and body when the app is dark), with roomy padding and readable
// structure: a heading, short paragraphs, and "- " lines drawn as bullets.
//
// ThemedTaskDialog takes the same TASKDIALOGCONFIG the app used with Windows'
// TaskDialogIndirect (buttons, common buttons, command links, radio buttons,
// expandable details, a verification check box), and ThemedMessageBox takes
// MessageBoxW's arguments, so every existing pop-up moves over unchanged.
#pragma once

#include <windows.h>
#include <commctrl.h>

#include <cstdint>
#include <vector>

namespace spikebuster::dialogs {

// UI tests (tests/ui) drive the dialogs from another process:
// - WM_COPY (sent) puts the dialog's text on the clipboard: heading, body, then one
//   "[id] title" line per button, command link and radio button. Ctrl+C does the same.
// - kPressMessage (posted, wParam = id) presses that button or command link, or picks
//   that radio button. Unknown ids do nothing.
// - kExpandMessage (sent, wParam 1 or 0) opens or closes the details behind the link.
// - kClippedMessage (sent) returns how many single-line texts (the details link, the
//   buttons) were drawn narrower than they measure, at the last paint: 0 when all fit.
constexpr UINT kPressMessage = WM_APP + 0x3A1;
constexpr UINT kExpandMessage = WM_APP + 0x3A2;
constexpr UINT kClippedMessage = WM_APP + 0x3A3;
// For the UI test's layout check: 1 for a check box, 2 for another button drawn without a border, 3 for a switch.
constexpr UINT kUnboxedMessage = WM_APP + 0x3A4;
// The same, to a page: its card number wParam (the expanded view), in the page's coordinates. lParam 0 gives left and top,
// 1 right and bottom, 2 whether it is a card (0: a line); -1 when there is no such card.
constexpr UINT kCardMessage = WM_APP + 0x3A5;

// Colors follow the app: call when the theme changes.
void SetDark(bool dark);
bool IsDark();

HRESULT ThemedTaskDialog(const TASKDIALOGCONFIG* config, int* pressed, int* radio, BOOL* verification);
int ThemedMessageBox(HWND owner, const wchar_t* text, const wchar_t* caption, UINT type);

// For the CI screenshots: draws the dialog's client area at `dpi` into 32-bit pixels,
// with its details open when `expanded`. `clipped` gets kClippedMessage's count, `wrappedNotes`
// how many command links have a note that takes more than one line.
bool RenderPreview(const TASKDIALOGCONFIG* config, UINT dpi, int& width, int& height, std::vector<uint32_t>& pixels,
                   bool expanded = false, int* clipped = nullptr, int* wrappedNotes = nullptr);

} // namespace spikebuster::dialogs
