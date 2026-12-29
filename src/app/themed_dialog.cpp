#include "ui_face.h"
#include "themed_dialog.h"

#include <dwmapi.h>
#include <windowsx.h>

#include "../core/text.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace spikebuster::dialogs {
namespace {

bool g_dark = true;

struct Palette {
    COLORREF bg, footer, text, muted, border, hover, accent, accentHover, onAccent, info, warning, error, focus;
};

Palette Colors() {
    if (g_dark) return {RGB(30, 33, 39), RGB(23, 25, 30), RGB(238, 241, 245), RGB(166, 174, 187), RGB(139, 144, 153),
                        RGB(50, 55, 65), RGB(41, 121, 214), RGB(56, 138, 232), RGB(255, 255, 255), RGB(74, 166, 255),
                        RGB(245, 194, 66), RGB(239, 99, 99), RGB(238, 241, 245)};
    return {RGB(255, 255, 255), RGB(243, 245, 248), RGB(28, 31, 36), RGB(88, 94, 104), RGB(128, 134, 144),
            RGB(229, 233, 238), RGB(0, 95, 184), RGB(0, 84, 163), RGB(255, 255, 255), RGB(0, 95, 184),
            RGB(176, 112, 0), RGB(196, 43, 43), RGB(28, 31, 36)};
}

enum class Kind { Button, Command, Radio, Check, Details };
enum class Tone { None, Info, Warning, Error };

struct Hit {
    Kind kind;
    int id;            // Button id, radio id; 0 for the check box and details link.
    RECT rect;
};

struct Block {
    bool bullet = false;
    bool gapBefore = false;   // A blank line came before it.
    std::wstring text;
};

struct Choice {
    int id;
    std::wstring title;
    std::wstring note;   // Command links: the text after the first line break.
};

struct State {
    std::wstring windowTitle, heading, details, verifyText, showText, hideText;
    std::vector<Block> body;
    std::vector<Choice> buttons, commands, radios;
    Tone tone = Tone::None;
    int defaultId = 0;
    int radio = 0;
    bool verify = false;
    bool expanded = false;
    bool cancelable = true;
    int cancelId = IDCANCEL;
    int result = IDCANCEL;
    bool done = false;
    HWND owner = nullptr;
    HWND window = nullptr;
    UINT dpi = 96;
    HFONT bodyFont = nullptr, boldFont = nullptr, headingFont = nullptr, noteFont = nullptr, iconFont = nullptr;
    std::vector<Hit> hits;
    int hover = -1, focus = -1, pressed = -1;
    bool keyboard = false;
    int clientW = 0, clientH = 0;
    int footerTop = 0;
    int clipped = 0;   // Single-line texts drawn narrower than they measure (UI tests).
    int commandColumns = 1;   // 2 when one column of command links is taller than the screen (FitHeight).
    int wrappedNotes = 0;     // Command links whose note took more than one line, at the last paint (pictures check).
    // Line breaks by font, width, balancing and text: layout runs on every paint.
    std::map<std::tuple<HFONT, int, double, std::wstring>, std::wstring> wrapped;
};

constexpr wchar_t kClass[] = L"Flatline.Dialog";

int Dip(const State& s, int value) { return MulDiv(value, static_cast<int>(s.dpi), 96); }

HFONT MakeFont(const State& s, int tenthsPt, int weight) {
    return CreateFontW(-MulDiv(tenthsPt, static_cast<int>(s.dpi), 720), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFace());
}

void FreeFonts(State& s) {
    s.wrapped.clear();
    for (HFONT* f : {&s.bodyFont, &s.boldFont, &s.headingFont, &s.noteFont, &s.iconFont}) if (*f) { DeleteObject(*f); *f = nullptr; }
}

void MakeFonts(State& s) {
    FreeFonts(s);
    s.bodyFont = MakeFont(s, 105, FW_NORMAL);
    s.boldFont = MakeFont(s, 105, FW_SEMIBOLD);
    s.headingFont = MakeFont(s, 135, FW_SEMIBOLD);
    s.noteFont = MakeFont(s, 90, FW_NORMAL);
    s.iconFont = MakeFont(s, 120, FW_SEMIBOLD);
}

std::wstring Trimmed(std::wstring text) {
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\r' || text.back() == L'\t')) text.pop_back();
    size_t start = 0;
    while (start < text.size() && (text[start] == L' ' || text[start] == L'\t')) ++start;
    return text.substr(start);
}

// "- item" and "• item" lines become bullets; blank lines separate paragraphs.
std::vector<Block> ParseBody(const std::wstring& text) {
    std::vector<Block> blocks;
    bool gap = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t end = text.find(L'\n', pos);
        std::wstring line = Trimmed(text.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos));
        pos = end == std::wstring::npos ? text.size() + 1 : end + 1;
        if (line.empty()) { gap = !blocks.empty(); continue; }
        Block block;
        block.gapBefore = gap;
        gap = false;
        if (line.rfind(L"- ", 0) == 0 || line.rfind(L"• ", 0) == 0 || line.rfind(L"* ", 0) == 0) {
            block.bullet = true;
            line = Trimmed(line.substr(2));
        }
        block.text = line;
        blocks.push_back(std::move(block));
    }
    return blocks;
}

int TextHeight(HDC dc, HFONT font, const std::wstring& text, int width) {
    if (text.empty()) return 0;
    HGDIOBJ old = SelectObject(dc, font);
    RECT r{0, 0, width, 0};
    DrawTextW(dc, text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
    SelectObject(dc, old);
    return r.bottom;
}

// Width as DrawTextW draws one line, font fallback included.
int DrawnWidth(HDC dc, HFONT font, const std::wstring& text) {
    if (text.empty()) return 0;
    HGDIOBJ old = SelectObject(dc, font);
    RECT r{0, 0, 0, 0};
    DrawTextW(dc, text.c_str(), -1, &r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    return r.right;
}

// Layout widths are measured the way PaintText draws (1.56). GetTextExtentPoint32 skips
// font fallback, so a glyph Segoe UI lacks (the details link's arrow) measured narrower
// than it drew, and the link lost its last letter ("Show me how to fix it mysel").
int TextWidth(HDC dc, HFONT font, const std::wstring& text) { return DrawnWidth(dc, font, text); }

// A paragraph's line breaks for `width`: a plain wrap, evened out when it would end on
// a short last line (a lone word or two, under 40% of the width), as tooltips do.
// shortLast 0 keeps the plain wrap: inside a command link's frame, evened-out lines
// stop halfway and look like wrong line breaks (2.15).
const std::wstring& Wrapped(State& s, HDC dc, HFONT font, const std::wstring& text, int width, double shortLast = 0.4) {
    auto key = std::make_tuple(font, width, shortLast, text);
    auto found = s.wrapped.find(key);
    if (found != s.wrapped.end()) return found->second;
    std::wstring out = core::BalanceWrap(text, width, [dc, font](const std::wstring& t) { return TextWidth(dc, font, t); }, shortLast);
    return s.wrapped.emplace(std::move(key), std::move(out)).first->second;
}

// Counts a single-line text that needs more room than `r` gives it.
void CheckFits(State& s, HDC dc, HFONT font, const std::wstring& text, const RECT& r) {
    if (DrawnWidth(dc, font, text) > r.right - r.left) ++s.clipped;
}

void Fill(HDC dc, const RECT& r, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

void RoundRectFill(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int radius) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(dc, brush), oldPen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, oldBrush); SelectObject(dc, oldPen);
    DeleteObject(brush); DeleteObject(pen);
}

void PaintText(HDC dc, HFONT font, COLORREF color, const std::wstring& text, RECT r, UINT flags) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

// Lays the dialog out at the current width; paints too when `paint` is set.
// Returns the client height it needs.
int Layout(State& s, HDC dc, bool paint) {
    const Palette c = Colors();
    const int pad = Dip(s, 24), w = s.clientW;
    s.hits.clear();
    if (paint) s.clipped = s.wrappedNotes = 0;
    if (paint) Fill(dc, RECT{0, 0, w, s.clientH}, c.bg);
    SetBkMode(dc, TRANSPARENT);
    int y = pad;

    // Heading, with a round tone mark to its left.
    int textLeft = pad;
    if (s.tone != Tone::None) {
        const int mark = Dip(s, 26);
        const COLORREF color = s.tone == Tone::Warning ? c.warning : s.tone == Tone::Error ? c.error : c.info;
        if (paint) {
            HBRUSH brush = CreateSolidBrush(color);
            HPEN pen = CreatePen(PS_SOLID, 1, color);
            HGDIOBJ ob = SelectObject(dc, brush), op = SelectObject(dc, pen);
            Ellipse(dc, pad, y + Dip(s, 1), pad + mark, y + Dip(s, 1) + mark);
            SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(brush); DeleteObject(pen);
            PaintText(dc, s.iconFont, s.tone == Tone::Warning ? RGB(28, 24, 10) : RGB(255, 255, 255),
                s.tone == Tone::Info ? L"i" : L"!", RECT{pad, y + Dip(s, 1), pad + mark, y + Dip(s, 1) + mark}, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        textLeft = pad + mark + Dip(s, 12);
    }
    const int headingW = w - pad - textLeft;
    const std::wstring& heading = Wrapped(s, dc, s.headingFont, s.heading, headingW);
    const int headingH = std::max(TextHeight(dc, s.headingFont, heading, headingW), s.tone != Tone::None ? Dip(s, 28) : 0);
    if (paint) PaintText(dc, s.headingFont, c.text, heading, RECT{textLeft, y, w - pad, y + headingH}, DT_WORDBREAK);
    y += headingH;

    // Body: short paragraphs and bullets, aligned with the heading text, or with the
    // command links when there are any (2.15).
    const int left = s.commands.empty() ? textLeft : pad, width = w - pad - left;
    const double shortLast = s.commands.empty() ? 0.4 : 0;   // Above the wide frames, lines fill the width too.
    if (!s.body.empty()) y += Dip(s, 12);
    for (size_t i = 0; i < s.body.size(); ++i) {
        const auto& b = s.body[i];
        if (i > 0) y += b.gapBefore ? Dip(s, 12) : Dip(s, b.bullet ? 4 : 6);
        if (b.bullet) {
            const int indent = Dip(s, 16);
            const std::wstring& text = Wrapped(s, dc, s.bodyFont, b.text, width - indent, shortLast);
            const int h = TextHeight(dc, s.bodyFont, text, width - indent);
            if (paint) {
                PaintText(dc, s.bodyFont, c.muted, L"•", RECT{left + Dip(s, 2), y, left + indent, y + h}, DT_LEFT | DT_TOP | DT_SINGLELINE);
                PaintText(dc, s.bodyFont, c.text, text, RECT{left + indent, y, w - pad, y + h}, DT_WORDBREAK);
            }
            y += h;
        } else {
            // "Needs fixing:" above a list reads as a small label.
            const bool label = !b.text.empty() && b.text.back() == L':' && i + 1 < s.body.size() && s.body[i + 1].bullet;
            HFONT font = label ? s.boldFont : s.bodyFont;
            const std::wstring& text = Wrapped(s, dc, font, b.text, width, shortLast);
            const int h = TextHeight(dc, font, text, width);
            if (paint) PaintText(dc, font, c.text, text, RECT{left, y, w - pad, y + h}, DT_WORDBREAK);
            y += h;
        }
    }

    // Radio buttons.
    if (!s.radios.empty()) y += Dip(s, 14);
    for (const auto& r : s.radios) {
        const int dot = Dip(s, 16), gap = Dip(s, 10);
        const int h = std::max(TextHeight(dc, s.bodyFont, r.title, width - dot - gap), dot) + Dip(s, 8);
        RECT row{left - Dip(s, 6), y, w - pad + Dip(s, 6), y + h};
        const int index = static_cast<int>(s.hits.size());
        s.hits.push_back({Kind::Radio, r.id, row});
        if (paint) {
            if (s.hover == index) RoundRectFill(dc, row, c.hover, c.hover, Dip(s, 8));
            const int cy = y + Dip(s, 4) + (TextHeight(dc, s.bodyFont, L"A", 1000) - dot) / 2;
            const bool on = s.radio == r.id;
            RECT circle{left, cy, left + dot, cy + dot};
            HBRUSH brush = CreateSolidBrush(on ? c.accent : c.bg);
            HPEN pen = CreatePen(PS_SOLID, std::max(1, Dip(s, 1)), on ? c.accent : c.border);
            HGDIOBJ ob = SelectObject(dc, brush), op = SelectObject(dc, pen);
            Ellipse(dc, circle.left, circle.top, circle.right, circle.bottom);
            SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(brush); DeleteObject(pen);
            if (on) {
                const int in = Dip(s, 5);
                HBRUSH dotBrush = CreateSolidBrush(c.onAccent);
                HPEN none = CreatePen(PS_SOLID, 1, c.onAccent);
                ob = SelectObject(dc, dotBrush); op = SelectObject(dc, none);
                Ellipse(dc, circle.left + in, circle.top + in, circle.right - in, circle.bottom - in);
                SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(dotBrush); DeleteObject(none);
            }
            PaintText(dc, s.bodyFont, c.text, r.title, RECT{left + dot + gap, y + Dip(s, 4), w - pad, y + h}, DT_WORDBREAK);
            if (s.keyboard && s.focus == index) { RECT f = row; FrameRect(dc, &f, static_cast<HBRUSH>(GetStockObject(g_dark ? WHITE_BRUSH : BLACK_BRUSH))); }
        }
        y += h + Dip(s, 2);
    }

    // Command links: one wide button per choice, title and a short note. They span the whole
    // dialog, mark included, so both margins are the same.
    if (!s.commands.empty()) y += Dip(s, 16);
    const int gap = Dip(s, 8), innerPad = Dip(s, 12);
    const size_t columns = static_cast<size_t>(s.commandColumns);
    for (size_t first = 0; first < s.commands.size(); first += columns) {
        if (first) y += gap;
        const size_t end = std::min(first + columns, s.commands.size());
        const int inRow = static_cast<int>(end - first);   // A last one alone takes the whole row.
        const int boxW = (w - pad * 2 - gap * (inRow - 1)) / inRow, textW = boxW - innerPad * 2;
        int rowH = 0;
        for (size_t i = first; i < end; ++i) {
            const auto& cmd = s.commands[i];
            const int th = TextHeight(dc, s.boldFont, Wrapped(s, dc, s.boldFont, cmd.title, textW, 0), textW);
            const int nh = TextHeight(dc, s.noteFont, Wrapped(s, dc, s.noteFont, cmd.note, textW, 0), textW);
            rowH = std::max(rowH, th + (nh ? nh + Dip(s, 2) : 0) + innerPad * 2 - Dip(s, 4));
        }
        for (size_t i = first; i < end; ++i) {
            const auto& cmd = s.commands[i];
            const int x = pad + static_cast<int>(i - first) * (boxW + gap);
            const RECT box{x, y, x + boxW, y + rowH};
            const int index = static_cast<int>(s.hits.size());
            s.hits.push_back({Kind::Command, cmd.id, box});
            if (!paint) continue;
            const std::wstring& title = Wrapped(s, dc, s.boldFont, cmd.title, textW, 0);
            const std::wstring& note = Wrapped(s, dc, s.noteFont, cmd.note, textW, 0);
            const int th = TextHeight(dc, s.boldFont, title, textW);
            const bool hot = s.hover == index;
            RoundRectFill(dc, box, hot ? c.hover : c.bg, hot ? c.accent : c.border, Dip(s, 8));
            PaintText(dc, s.boldFont, c.text, title, RECT{box.left + innerPad, box.top + innerPad - Dip(s, 2), box.right - innerPad, box.top + innerPad + th}, DT_WORDBREAK);
            if (!note.empty()) PaintText(dc, s.noteFont, c.muted, note, RECT{box.left + innerPad, box.top + innerPad + th, box.right - innerPad, box.bottom}, DT_WORDBREAK);
            if (note.find(L'\n') != std::wstring::npos) ++s.wrappedNotes;
            if (s.keyboard && s.focus == index) { RECT f = box; InflateRect(&f, Dip(s, 2), Dip(s, 2)); FrameRect(dc, &f, static_cast<HBRUSH>(GetStockObject(g_dark ? WHITE_BRUSH : BLACK_BRUSH))); }
        }
        y += rowH;
    }

    // Details, behind a link.
    if (!s.details.empty()) {
        y += Dip(s, 14);
        const std::wstring link = s.expanded ? L"▴  " + s.hideText : L"▾  " + s.showText;
        const int lw = TextWidth(dc, s.bodyFont, link), lh = TextHeight(dc, s.bodyFont, link, 10000);
        RECT linkRect{left - Dip(s, 4), y - Dip(s, 2), left + lw + Dip(s, 4), y + lh + Dip(s, 2)};
        const int index = static_cast<int>(s.hits.size());
        s.hits.push_back({Kind::Details, 0, linkRect});
        if (paint) {
            const RECT textRect{left, y, left + lw + 1, y + lh};
            CheckFits(s, dc, s.bodyFont, link, textRect);
            PaintText(dc, s.bodyFont, s.hover == index ? c.accentHover : c.info, link, textRect, DT_SINGLELINE);
            if (s.keyboard && s.focus == index) FrameRect(dc, &linkRect, static_cast<HBRUSH>(GetStockObject(g_dark ? WHITE_BRUSH : BLACK_BRUSH)));
        }
        y += lh;
        if (s.expanded) {
            y += Dip(s, 8);
            const auto blocks = ParseBody(s.details);
            for (size_t i = 0; i < blocks.size(); ++i) {
                const auto& b = blocks[i];
                if (i > 0) y += b.gapBefore ? Dip(s, 10) : Dip(s, 4);
                const int indent = b.bullet ? Dip(s, 16) : 0;
                const std::wstring& text = Wrapped(s, dc, s.noteFont, b.text, width - indent);
                const int h = TextHeight(dc, s.noteFont, text, width - indent);
                if (paint) {
                    if (b.bullet) PaintText(dc, s.noteFont, c.muted, L"•", RECT{left + Dip(s, 2), y, left + indent, y + h}, DT_SINGLELINE);
                    PaintText(dc, s.noteFont, c.muted, text, RECT{left + indent, y, w - pad, y + h}, DT_WORDBREAK);
                }
                y += h;
            }
        }
    }
    y += pad;

    // Footer: the check box on the left, buttons on the right.
    const int buttonH = Dip(s, 32), footerPad = Dip(s, 16);
    std::vector<int> widths;
    int total = 0;
    for (const auto& b : s.buttons) {
        const int bw = std::max(Dip(s, 96), TextWidth(dc, s.bodyFont, b.title) + Dip(s, 32));
        widths.push_back(bw);
        total += bw + (widths.size() > 1 ? Dip(s, 8) : 0);
    }
    int checkW = 0, checkH = 0;
    const int box = Dip(s, 18), boxGap = Dip(s, 8);
    if (!s.verifyText.empty()) {
        checkW = std::min(w - pad * 2 - total - Dip(s, 16), TextWidth(dc, s.bodyFont, s.verifyText) + box + boxGap);
        checkH = TextHeight(dc, s.bodyFont, s.verifyText, std::max(Dip(s, 40), checkW - box - boxGap));
    }
    const bool stack = !s.verifyText.empty() && checkW < Dip(s, 140);   // Too narrow beside the buttons: check box above them.
    if (stack) checkW = w - pad * 2;
    const int footerH = s.buttons.empty() && s.verifyText.empty() ? 0
        : footerPad * 2 + std::max(buttonH, stack ? 0 : checkH) + (stack ? checkH + Dip(s, 12) : 0);
    s.footerTop = y;
    if (footerH) {
        if (paint) {
            Fill(dc, RECT{0, y, w, y + footerH}, c.footer);
            Fill(dc, RECT{0, y, w, y + std::max(1, Dip(s, 1))}, g_dark ? RGB(48, 52, 61) : RGB(224, 228, 234));
        }
        int rowTop = y + footerPad;
        if (!s.verifyText.empty()) {
            const int checkTop = stack ? rowTop : y + footerPad + (buttonH - checkH) / 2;
            RECT row{pad - Dip(s, 4), checkTop - Dip(s, 2), pad + checkW + Dip(s, 4), checkTop + checkH + Dip(s, 2)};
            const int index = static_cast<int>(s.hits.size());
            s.hits.push_back({Kind::Check, 0, row});
            if (paint) {
                const int by = checkTop + (TextHeight(dc, s.bodyFont, L"A", 1000) - box) / 2;
                RECT b{pad, by, pad + box, by + box};
                RoundRectFill(dc, b, s.verify ? c.accent : c.bg, s.verify ? c.accent : c.border, Dip(s, 4));
                if (s.verify) PaintText(dc, s.boldFont, c.onAccent, L"✓", b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                PaintText(dc, s.bodyFont, c.text, s.verifyText, RECT{pad + box + boxGap, checkTop, pad + checkW, checkTop + checkH}, DT_WORDBREAK);
                if (s.keyboard && s.focus == index) FrameRect(dc, &row, static_cast<HBRUSH>(GetStockObject(g_dark ? WHITE_BRUSH : BLACK_BRUSH)));
            }
            if (stack) rowTop += checkH + Dip(s, 12);
        }
        int x = w - pad - total;
        for (size_t i = 0; i < s.buttons.size(); ++i) {
            RECT r{x, rowTop, x + widths[i], rowTop + buttonH};
            const int index = static_cast<int>(s.hits.size());
            s.hits.push_back({Kind::Button, s.buttons[i].id, r});
            if (paint) {
                // Cancel, Close and No never take the accent fill: the real choices stand out.
                const int id = s.buttons[i].id;
                const bool primary = id == s.defaultId && id != IDCANCEL && id != IDCLOSE && id != IDNO;
                const bool hot = s.hover == index;
                const COLORREF fill = primary ? (hot ? c.accentHover : c.accent) : (hot ? c.hover : c.bg);
                RoundRectFill(dc, r, fill, primary ? fill : c.border, Dip(s, 8));
                CheckFits(s, dc, s.bodyFont, s.buttons[i].title, r);
                PaintText(dc, s.bodyFont, primary ? c.onAccent : c.text, s.buttons[i].title, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                if (s.keyboard && s.focus == index) { RECT f = r; InflateRect(&f, Dip(s, 3), Dip(s, 3)); FrameRect(dc, &f, static_cast<HBRUSH>(GetStockObject(g_dark ? WHITE_BRUSH : BLACK_BRUSH))); }
            }
            x += widths[i] + Dip(s, 8);
        }
        y += footerH;
    }
    return y;
}

// A long message taller than the screen (a 4K TV at 300% has 720 DIP): widen the
// dialog in steps, up to `maxW`, until its client area fits in `maxH`. A long list of
// command links gains nothing from width alone: it goes to two columns.
int FitHeight(State& s, HDC dc, int maxW, int maxH) {
    int height = Layout(s, dc, false);
    while (height > maxH && s.clientW + Dip(s, 40) <= maxW) {
        s.clientW += Dip(s, 40);
        height = Layout(s, dc, false);
    }
    if (height > maxH && s.commands.size() > 2) {
        s.commandColumns = 2;
        height = Layout(s, dc, false);
    }
    return height;
}

void Resize(State& s, bool center) {
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(s.window, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(s.window, GWL_EXSTYLE));
    HMONITOR monitor = MonitorFromWindow(s.owner && IsWindowVisible(s.owner) ? s.owner : s.window, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)}; GetMonitorInfoW(monitor, &mi);
    RECT chrome{0, 0, 0, 0};
    AdjustWindowRectExForDpi(&chrome, style, FALSE, exStyle, s.dpi);
    const int chromeW = chrome.right - chrome.left, chromeH = chrome.bottom - chrome.top;
    const int workW = mi.rcWork.right - mi.rcWork.left, workH = mi.rcWork.bottom - mi.rcWork.top;
    HDC dc = GetDC(s.window);
    const int height = FitHeight(s, dc, std::min(workW * 9 / 10 - chromeW, Dip(s, 900)), workH - chromeH);
    ReleaseDC(s.window, dc);
    s.clientH = height;
    RECT frame{0, 0, s.clientW, s.clientH};
    AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, s.dpi);
    const int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
    RECT current{}; GetWindowRect(s.window, &current);
    int x = current.left, y = current.top;
    if (center) {
        RECT anchor = mi.rcWork;
        if (s.owner && IsWindowVisible(s.owner) && !IsIconic(s.owner)) GetWindowRect(s.owner, &anchor);
        x = (anchor.left + anchor.right - fw) / 2;
        y = (anchor.top + anchor.bottom - fh) / 2;
    }
    x = std::clamp(x, static_cast<int>(mi.rcWork.left), std::max(static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right) - fw));
    y = std::clamp(y, static_cast<int>(mi.rcWork.top), std::max(static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom) - fh));
    SetWindowPos(s.window, nullptr, x, y, fw, fh, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(s.window, nullptr, FALSE);
}

int HitAt(const State& s, POINT p) {
    for (size_t i = 0; i < s.hits.size(); ++i) if (PtInRect(&s.hits[i].rect, p)) return static_cast<int>(i);
    return -1;
}

void Activate(State& s, int index) {
    if (index < 0 || index >= static_cast<int>(s.hits.size())) return;
    const Hit hit = s.hits[static_cast<size_t>(index)];
    switch (hit.kind) {
    case Kind::Button: case Kind::Command: s.result = hit.id; s.done = true; break;
    case Kind::Radio: s.radio = hit.id; InvalidateRect(s.window, nullptr, FALSE); break;
    case Kind::Check: s.verify = !s.verify; InvalidateRect(s.window, nullptr, FALSE); break;
    case Kind::Details: s.expanded = !s.expanded; Resize(s, false); break;
    }
}

void MoveFocus(State& s, int step) {
    if (s.hits.empty()) return;
    const int count = static_cast<int>(s.hits.size());
    s.focus = s.focus < 0 ? (step > 0 ? 0 : count - 1) : (s.focus + step + count) % count;
    s.keyboard = true;
    InvalidateRect(s.window, nullptr, FALSE);
}

// The dialog's text on the clipboard (Ctrl+C, and WM_COPY for the UI tests).
void CopyDialogText(const State& s, HWND window) {
    std::wstring text = s.heading + L"\r\n";
    for (const auto& b : s.body) text += (b.bullet ? L"- " : L"") + b.text + L"\r\n";
    for (const auto* list : {&s.radios, &s.commands, &s.buttons})
        for (const auto& c : *list) text += L"[" + std::to_wstring(c.id) + L"] " + c.title + (c.note.empty() ? L"" : L": " + c.note) + L"\r\n";
    if (!OpenClipboard(window)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(memory)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(memory);
            if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        } else GlobalFree(memory);
    }
    CloseClipboard();
}

LRESULT CALLBACK DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_NCCREATE: {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        break;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC target = BeginPaint(window, &ps);
        if (s) {
            RECT client{}; GetClientRect(window, &client);
            HDC dc = CreateCompatibleDC(target);
            HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1, static_cast<int>(client.right)), std::max(1, static_cast<int>(client.bottom)));
            HGDIOBJ old = SelectObject(dc, bitmap);
            s->clientH = client.bottom;
            Layout(*s, dc, true);
            BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
            SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc);
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!s) break;
        const int hit = HitAt(*s, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        if (hit != s->hover) { s->hover = hit; InvalidateRect(window, nullptr, FALSE); }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
        SetCursor(LoadCursorW(nullptr, hit >= 0 ? IDC_HAND : IDC_ARROW));
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && s && s->hover >= 0) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSELEAVE:
        if (s && s->hover >= 0) { s->hover = -1; InvalidateRect(window, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN:
        if (s) { s->pressed = HitAt(*s, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}); s->keyboard = false; SetCapture(window); }
        return 0;
    case WM_LBUTTONUP:
        if (s) {
            ReleaseCapture();
            const int hit = HitAt(*s, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            if (hit >= 0 && hit == s->pressed) { s->focus = hit; Activate(*s, hit); }
            s->pressed = -1;
        }
        return 0;
    case WM_KEYDOWN:
        if (!s) break;
        switch (wParam) {
        case 'C': if (GetKeyState(VK_CONTROL) < 0) { CopyDialogText(*s, window); return 0; } break;
        case VK_ESCAPE: if (s->cancelable) { s->result = s->cancelId; s->done = true; } return 0;
        case VK_TAB: MoveFocus(*s, GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0;
        case VK_DOWN: case VK_RIGHT: MoveFocus(*s, 1); return 0;
        case VK_UP: case VK_LEFT: MoveFocus(*s, -1); return 0;
        case VK_SPACE: if (s->focus >= 0) Activate(*s, s->focus); return 0;
        case VK_RETURN:
            if (s->focus >= 0 && s->keyboard) Activate(*s, s->focus);
            else if (s->defaultId) { s->result = s->defaultId; s->done = true; }
            return 0;
        default: break;
        }
        break;
    case WM_DPICHANGED:
        if (s) {
            const UINT old = s->dpi ? s->dpi : 96;
            s->dpi = HIWORD(wParam);
            s->clientW = MulDiv(s->clientW, static_cast<int>(s->dpi), static_cast<int>(old));
            MakeFonts(*s);
            Resize(*s, false);
        }
        return 0;
    case WM_COPY:
        if (s) CopyDialogText(*s, window);
        return 0;
    case kExpandMessage:
        if (s && !s->details.empty() && s->expanded != (wParam != 0)) { s->expanded = wParam != 0; Resize(*s, false); UpdateWindow(window); }
        return s ? 1 : 0;
    case kClippedMessage:
        return s ? s->clipped : -1;
    case kPressMessage:
        if (!s) return 0;
        for (const auto& c : s->radios)
            if (c.id == static_cast<int>(wParam)) { s->radio = c.id; InvalidateRect(window, nullptr, FALSE); return 1; }
        for (const auto* list : {&s->buttons, &s->commands})
            for (const auto& c : *list)
                if (c.id == static_cast<int>(wParam)) { s->result = c.id; s->done = true; return 1; }
        return 0;
    case WM_CLOSE:
        if (s && s->cancelable) { s->result = s->cancelId; s->done = true; }
        return 0;
    default: break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// Width from the amount of text: 440 DIP, 520 for long messages, 680 for lists, 520 with command links.
int InitialWidth(const State& s) {
    size_t chars = s.heading.size() + s.details.size();
    for (const auto& b : s.body) chars += b.text.size();
    int width = Dip(s, chars > 1400 ? 680 : chars > 700 ? 520 : 440);
    if (!s.commands.empty()) width = std::max(width, Dip(s, 520));
    return width;
}

int Run(State& s) {
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DialogProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    if (s.owner && !IsWindow(s.owner)) s.owner = nullptr;
    const bool ownerEnabled = s.owner && IsWindowEnabled(s.owner);
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    s.window = CreateWindowExW(WS_EX_DLGMODALFRAME | (s.owner && IsWindowVisible(s.owner) ? 0 : WS_EX_TOPMOST), kClass,
        s.windowTitle.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, s.owner, nullptr, instance, &s);
    if (!s.window) return 0;
    s.dpi = GetDpiForWindow(s.window);
    if (!s.dpi) s.dpi = 96;
    const BOOL dark = g_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(s.window, 20, &dark, sizeof(dark));   // DWMWA_USE_IMMERSIVE_DARK_MODE.
    MakeFonts(s);
    s.clientW = InitialWidth(s);
    Resize(s, true);
    if (ownerEnabled) EnableWindow(s.owner, FALSE);
    ShowWindow(s.window, SW_SHOW);
    SetForegroundWindow(s.window);
    SetFocus(s.window);
    MSG msg{};
    bool quit = false;
    WPARAM quitCode = 0;
    while (!s.done) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) { quit = true; quitCode = msg.wParam; break; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (ownerEnabled) EnableWindow(s.owner, TRUE);
    DestroyWindow(s.window);
    if (s.owner && IsWindowVisible(s.owner)) SetActiveWindow(s.owner);
    FreeFonts(s);
    if (quit) { PostQuitMessage(static_cast<int>(quitCode)); return s.cancelId; }
    return s.result;
}

std::wstring Resource(PCWSTR text) {
    if (!text) return {};
    if (IS_INTRESOURCE(text)) return {};
    return text;
}

} // namespace

void SetDark(bool dark) { g_dark = dark; }
bool IsDark() { return g_dark; }

namespace {
void FromConfig(State& s, const TASKDIALOGCONFIG* config) {
    s.owner = config->hwndParent;
    s.windowTitle = Resource(config->pszWindowTitle);
    if (s.windowTitle.empty()) s.windowTitle = L"Flatline";
    s.heading = Resource(config->pszMainInstruction);
    s.body = ParseBody(Resource(config->pszContent));
    if (s.heading.empty() && !s.body.empty()) { s.heading = s.body.front().text; s.body.erase(s.body.begin()); }
    s.details = Resource(config->pszExpandedInformation);
    s.expanded = (config->dwFlags & TDF_EXPANDED_BY_DEFAULT) != 0;
    s.showText = Resource(config->pszCollapsedControlText);
    s.hideText = Resource(config->pszExpandedControlText);
    if (s.showText.empty()) s.showText = L"Show details";
    if (s.hideText.empty()) s.hideText = L"Hide details";
    s.verifyText = Resource(config->pszVerificationText);
    s.verify = (config->dwFlags & TDF_VERIFICATION_FLAG_CHECKED) != 0;
    const PCWSTR icon = config->pszMainIcon;
    s.tone = icon == TD_WARNING_ICON ? Tone::Warning : icon == TD_ERROR_ICON ? Tone::Error
        : icon == TD_INFORMATION_ICON || icon == TD_SHIELD_ICON ? Tone::Info : Tone::None;
    const bool commandLinks = (config->dwFlags & (TDF_USE_COMMAND_LINKS | TDF_USE_COMMAND_LINKS_NO_ICON)) != 0;
    for (UINT i = 0; i < config->cButtons; ++i) {
        const auto& b = config->pButtons[i];
        std::wstring text = Resource(b.pszButtonText);
        Choice choice{b.nButtonID, text, L""};
        if (commandLinks) {
            const auto br = text.find(L'\n');
            if (br != std::wstring::npos) { choice.title = text.substr(0, br); choice.note = Trimmed(text.substr(br + 1)); }
            s.commands.push_back(choice);
        } else {
            s.buttons.push_back(choice);
        }
    }
    const struct { TASKDIALOG_COMMON_BUTTON_FLAGS flag; int id; const wchar_t* text; } common[] = {
        {TDCBF_YES_BUTTON, IDYES, L"Yes"}, {TDCBF_NO_BUTTON, IDNO, L"No"}, {TDCBF_OK_BUTTON, IDOK, L"OK"},
        {TDCBF_RETRY_BUTTON, IDRETRY, L"Retry"}, {TDCBF_CANCEL_BUTTON, IDCANCEL, L"Cancel"}, {TDCBF_CLOSE_BUTTON, IDCLOSE, L"Close"},
    };
    for (const auto& c : common) if (config->dwCommonButtons & c.flag) s.buttons.push_back({c.id, c.text, L""});
    if (s.buttons.empty() && s.commands.empty()) s.buttons.push_back({IDOK, L"OK", L""});
    for (UINT i = 0; i < config->cRadioButtons; ++i) s.radios.push_back({config->pRadioButtons[i].nButtonID, Resource(config->pRadioButtons[i].pszButtonText), L""});
    if (!s.radios.empty()) s.radio = (config->dwFlags & TDF_NO_DEFAULT_RADIO_BUTTON) ? 0 : (config->nDefaultRadioButton ? config->nDefaultRadioButton : s.radios.front().id);
    s.defaultId = config->nDefaultButton;
    if (!s.defaultId) s.defaultId = !s.buttons.empty() ? s.buttons.front().id : 0;
    // Esc and the close box: Cancel or Close when there is one, else when cancellation is allowed.
    bool hasCancel = false;
    for (const int id : {IDCANCEL, IDCLOSE, IDNO}) {
        for (const auto& b : s.buttons) if (b.id == id) { hasCancel = true; s.cancelId = id; break; }
        if (hasCancel) break;
    }
    if (!hasCancel && s.buttons.size() == 1 && s.commands.empty()) { hasCancel = true; s.cancelId = s.buttons.front().id; }
    s.cancelable = hasCancel || (config->dwFlags & TDF_ALLOW_DIALOG_CANCELLATION) != 0;
    if (!hasCancel) s.cancelId = IDCANCEL;
}
} // namespace

HRESULT ThemedTaskDialog(const TASKDIALOGCONFIG* config, int* pressed, int* radio, BOOL* verification) {
    if (!config) return E_INVALIDARG;
    State s;
    FromConfig(s, config);
    const int result = Run(s);
    if (pressed) *pressed = result;
    if (radio) *radio = s.radio;
    if (verification) *verification = s.verify ? TRUE : FALSE;
    return S_OK;
}

int ThemedMessageBox(HWND owner, const wchar_t* text, const wchar_t* caption, UINT type) {
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = owner;
    config.pszWindowTitle = caption;
    // A short message is the heading; a longer one keeps its first paragraph as the heading.
    std::wstring all = text ? text : L"";
    std::wstring heading = all, content;
    const auto split = all.find(L"\n\n");
    if (split != std::wstring::npos) { heading = all.substr(0, split); content = all.substr(split + 2); }
    config.pszMainInstruction = heading.c_str();
    config.pszContent = content.empty() ? nullptr : content.c_str();
    switch (type & MB_ICONMASK) {
    case MB_ICONWARNING: config.pszMainIcon = TD_WARNING_ICON; break;
    case MB_ICONERROR: config.pszMainIcon = TD_ERROR_ICON; break;
    case MB_ICONINFORMATION: case MB_ICONQUESTION: config.pszMainIcon = TD_INFORMATION_ICON; break;
    default: break;
    }
    switch (type & MB_TYPEMASK) {
    case MB_OKCANCEL: config.dwCommonButtons = TDCBF_OK_BUTTON | TDCBF_CANCEL_BUTTON; break;
    case MB_YESNO: config.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON; break;
    case MB_YESNOCANCEL: config.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON | TDCBF_CANCEL_BUTTON; break;
    case MB_RETRYCANCEL: config.dwCommonButtons = TDCBF_RETRY_BUTTON | TDCBF_CANCEL_BUTTON; break;
    default: config.dwCommonButtons = TDCBF_OK_BUTTON; break;
    }
    if ((type & MB_DEFMASK) == MB_DEFBUTTON2) {
        const UINT t = type & MB_TYPEMASK;
        config.nDefaultButton = t == MB_OKCANCEL || t == MB_RETRYCANCEL ? IDCANCEL : IDNO;
    }
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    int pressed = IDCANCEL;
    ThemedTaskDialog(&config, &pressed, nullptr, nullptr);
    const UINT t = type & MB_TYPEMASK;
    if (pressed == IDCANCEL && (t == MB_OK)) return IDOK;
    if (pressed == IDCANCEL && t == MB_YESNO) return IDNO;
    return pressed;
}

bool RenderPreview(const TASKDIALOGCONFIG* config, UINT dpi, int& width, int& height, std::vector<uint32_t>& pixels,
                   bool expanded, int* clipped, int* wrappedNotes) {
    if (!config) return false;
    State s;
    FromConfig(s, config);
    if (expanded && !s.details.empty()) s.expanded = true;
    s.dpi = dpi ? dpi : 96;
    MakeFonts(s);
    s.clientW = InitialWidth(s);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    // As on a 4K TV at 300%: 1280 x 720 DIP less the taskbar and the title bar.
    s.clientH = FitHeight(s, dc, Dip(s, 900), Dip(s, 640));
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = s.clientW;
    info.bmiHeader.biHeight = -s.clientH;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        Layout(s, dc, true);
        GdiFlush();
        if (clipped) *clipped = s.clipped;
        if (wrappedNotes) *wrappedNotes = s.wrappedNotes;
        width = s.clientW;
        height = s.clientH;
        pixels.assign(static_cast<const uint32_t*>(bits), static_cast<const uint32_t*>(bits) + static_cast<size_t>(width) * static_cast<size_t>(height));
        SelectObject(dc, old);
        ok = true;
    }
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    FreeFonts(s);
    return ok;
}

} // namespace spikebuster::dialogs
