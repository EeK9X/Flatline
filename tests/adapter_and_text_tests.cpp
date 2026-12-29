#include "check.h"
#include "core/dashes.h"

#include <cstdlib>

#include "core/adapter_telemetry.h"
#include "core/text.h"

using namespace spikebuster::core;

TEST(TrimAndLower) {
    CHECK_EQ(Trim(L"  a b \t\r\n"), std::wstring(L"a b"));
    CHECK_EQ(Trim(L"   "), std::wstring());
    CHECK_EQ(Lower(L"Steam.EXE"), std::wstring(L"steam.exe"));
}

TEST(SplitListTrimsLowersAndDropsEmpty) {
    const auto items = SplitList(L" Steam.exe, ,EpicGamesLauncher.exe,,gamebar.exe ");
    CHECK_EQ(items.size(), static_cast<size_t>(3));
    if (items.size() == 3) {
        CHECK_EQ(items[0], std::wstring(L"steam.exe"));
        CHECK_EQ(items[1], std::wstring(L"epicgameslauncher.exe"));
        CHECK_EQ(items[2], std::wstring(L"gamebar.exe"));
    }
}

TEST(RemoveFromListDropsOnlyThatItem) {
    CHECK_EQ(RemoveFromList(L"firefox.exe, SnippingTool.exe; spotify.exe", L"snippingtool.EXE"), std::wstring(L"firefox.exe, spotify.exe"));
    CHECK_EQ(RemoveFromList(L"snippingtool.exe", L"SnippingTool.exe"), std::wstring());
    CHECK_EQ(RemoveFromList(L"firefox.exe", L"chrome.exe"), std::wstring(L"firefox.exe"));
    CHECK_EQ(RemoveFromList(L"", L"chrome.exe"), std::wstring());
}

TEST(ParseDimensionsAcceptsSeparators) {
    int w = 0, h = 0;
    CHECK(ParseDimensions(L"3840x2160", w, h));
    CHECK_EQ(w, 3840); CHECK_EQ(h, 2160);
    CHECK(ParseDimensions(L" 2560 X 1440 ", w, h));
    CHECK_EQ(w, 2560); CHECK_EQ(h, 1440);
    CHECK(ParseDimensions(L"1920×1080", w, h));
    CHECK_EQ(w, 1920); CHECK_EQ(h, 1080);
}

TEST(ParseDimensionsRejectsBadInput) {
    int w = 0, h = 0;
    CHECK(!ParseDimensions(L"3840", w, h));
    CHECK(!ParseDimensions(L"0x100", w, h));
    CHECK(!ParseDimensions(L"100x0", w, h));
    CHECK(!ParseDimensions(L"40000x100", w, h));
    CHECK(!ParseDimensions(L"abcxdef", w, h));
}

TEST(AdapterRecordFreshness) {
    CHECK(IsAdapterRecordFresh(0.0));
    CHECK(IsAdapterRecordFresh(5.0));
    CHECK(IsAdapterRecordFresh(-1.0));
    CHECK(!IsAdapterRecordFresh(5.01));
    CHECK(!IsAdapterRecordFresh(60.0));
}

TEST(AdapterRecordParsesWhenPidMatches) {
    const std::wstring text =
        L"pid=4242\r\n"
        L"present=3840x2160\r\n"
        L"render = 2560x1440\r\n"
        L"output=3840x2160\r\n"
        L"Upscaler=DLSS\r\n"
        L"mode=Quality\r\n"
        L"runtime=DXGI\r\n"
        L"presentationModel=Hardware: Independent Flip\r\n"
        L"mpo=active\r\n"
        L"this line is ignored\r\n";
    const auto t = ParseAdapterTelemetry(text, 4242);
    CHECK(t.presentReported); CHECK_EQ(t.presentWidth, 3840); CHECK_EQ(t.presentHeight, 2160);
    CHECK(t.renderReported); CHECK_EQ(t.renderWidth, 2560); CHECK_EQ(t.renderHeight, 1440);
    CHECK(t.outputReported);
    CHECK_EQ(t.upscaler, std::wstring(L"DLSS"));
    CHECK_EQ(t.upscalerMode, std::wstring(L"Quality"));
    CHECK_EQ(t.presentRuntime, std::wstring(L"DXGI"));
    CHECK_EQ(t.presentationModel, std::wstring(L"Hardware: Independent Flip"));
    CHECK(t.mpoReported); CHECK(t.mpoActive);
}

TEST(AdapterRecordIgnoredWhenPidDiffers) {
    const auto t = ParseAdapterTelemetry(L"pid=1\npresent=1920x1080\n", 2);
    CHECK(!t.presentReported);
    CHECK_EQ(t.presentWidth, 0);
}

TEST(AdapterRecordIgnoredWithoutPidOrTarget) {
    CHECK(!ParseAdapterTelemetry(L"present=1920x1080\n", 7).presentReported);
    CHECK(!ParseAdapterTelemetry(L"pid=0\npresent=1920x1080\n", 0).presentReported);
}

TEST(AdapterRecordMpoValues) {
    CHECK(!ParseAdapterTelemetry(L"pid=9\nmpo=No\n", 9).mpoActive);
    CHECK(ParseAdapterTelemetry(L"pid=9\nmpo=No\n", 9).mpoReported);
    CHECK(ParseAdapterTelemetry(L"pid=9\nmpoActive=TRUE\n", 9).mpoActive);
    CHECK(!ParseAdapterTelemetry(L"pid=9\nmpo=maybe\n", 9).mpoReported);
}

TEST(AdapterRecordSurvivesMalformedValues) {
    const auto t = ParseAdapterTelemetry(L"pid=9\npresent=wide\nrender=1x1\n", 9);
    CHECK(!t.presentReported);
    CHECK(t.renderReported);
    CHECK(!ParseAdapterTelemetry(L"pid=notanumber\n", 9).renderReported);
}

// 1.53: tooltips end every sentence with a period and wrap evenly.
TEST(TooltipSentencesEnd) {
    CHECK_EQ(EndSentences(L"Your own cap"), std::wstring(L"Your own cap."));
    CHECK_EQ(EndSentences(L"No cap. Applies on the next game start\nSwitching back restores it  "),
             std::wstring(L"No cap. Applies on the next game start.\nSwitching back restores it."));
    CHECK_EQ(EndSentences(L"Automatic shows:\n• GPU and CPU (always)"), std::wstring(L"Automatic shows:\n• GPU and CPU (always)."));
    CHECK_EQ(EndSentences(L"Checking…\nDone!\nReally?"), std::wstring(L"Checking…\nDone!\nReally?"));
    CHECK_EQ(EndSentences(L"A.\n\nB"), std::wstring(L"A.\n\nB."));
    CHECK_EQ(EndSentences(L""), std::wstring());
}

namespace {
int Chars(const std::wstring& s) { return static_cast<int>(s.size()); }
std::vector<std::wstring> Lines(const std::wstring& s) {
    std::vector<std::wstring> out(1);
    for (wchar_t c : s) { if (c == L'\n') out.emplace_back(); else out.back() += c; }
    return out;
}
} // namespace

TEST(TooltipWrapIsEven) {
    // A plain wrap at 40 gives a 40-character line and a 10-character one; balanced gives two near 25.
    const std::wstring text = L"Flatline sets no cap. Set the target in the game's own settings.";
    const auto lines = Lines(BalanceWrap(text, 40, Chars));
    CHECK_EQ(lines.size(), static_cast<size_t>(2));
    const int a = Chars(lines[0]), b = Chars(lines[1]);
    CHECK(a <= 40 && b <= 40);
    CHECK(std::abs(a - b) <= 10);
    // Words are kept whole and in order.
    CHECK_EQ(lines[0] + L" " + lines[1], text);
}

TEST(TooltipWrapKeepsShortLinesAndBreaks) {
    CHECK_EQ(BalanceWrap(L"Short line.\nAnother.", 40, Chars), std::wstring(L"Short line.\nAnother."));
    CHECK_EQ(BalanceWrap(L"Anything", 0, Chars), std::wstring(L"Anything"));
    // Never more lines than a plain wrap, never wider than the limit.
    const std::wstring text = L"Keeps mostly bright screens, such as snow or menus, from getting too bright as a whole.\nEasier on an OLED.";
    const auto lines = Lines(BalanceWrap(text, 40, Chars));
    CHECK_EQ(lines.size(), static_cast<size_t>(4));
    for (const auto& line : lines) CHECK(Chars(line) <= 40);
    CHECK_EQ(lines.back(), std::wstring(L"Easier on an OLED."));
}

TEST(TooltipWrapIndentsBullets) {
    const auto lines = Lines(BalanceWrap(L"• Works much like NVIDIA Reflex, on any GPU and any game.", 40, Chars));
    CHECK_EQ(lines.size(), static_cast<size_t>(2));
    CHECK(lines[0].rfind(L"• ", 0) == 0);
    CHECK(lines[1].rfind(L"  ", 0) == 0 && lines[1][2] != L' ');
}

TEST(TooltipWrapKeepsMenuPathsTogether) {
    const std::wstring text = L"Not for anti-cheat games: Settings > Limiter decides what they use.";
    for (int width = 20; width <= 60; ++width) {
        const auto wrapped = BalanceWrap(text, width, Chars);
        for (const auto& line : Lines(wrapped)) CHECK(line.front() != L'>' && line.back() != L'>');
    }
}

// 1.56 dialogs: only a paragraph that would end on a short line (under 40%) is evened out.
TEST(DialogWrapEvensOnlyShortLastLines) {
    // Plain wrap at 40: a full line and "settings." (9 of 40): evened out.
    const std::wstring lone = L"Flatline sets no cap. Set the target in the game's own settings.";
    const auto even = Lines(BalanceWrap(lone, 40, Chars, 0.4));
    CHECK_EQ(even.size(), static_cast<size_t>(2));
    CHECK(Chars(even[1]) >= 16);
    // Plain wrap ends on a long line (over 40%): kept as the plain wrap, full width used.
    const std::wstring full = L"Each side uses the newest ten sessions of a minute or longer.";
    const auto plain = Lines(BalanceWrap(full, 40, Chars, 0.4));
    CHECK_EQ(plain[0], std::wstring(L"Each side uses the newest ten sessions"));
    CHECK(Chars(plain.back()) >= 16);
    for (const auto& line : plain) CHECK(Chars(line) <= 40);
    // 0.2 (dialogs since 2.15): only as many words move down as the last line needs, so the line above still fills the width.
    CHECK_EQ(BalanceWrap(L"Each side uses the newest ten sessions here.", 40, Chars, 0.2),
             std::wstring(L"Each side uses the newest ten\nsessions here."));
    // 0 (a choice's note, 2.15): lines are filled even when the last one is short.
    CHECK_EQ(BalanceWrap(lone, 40, Chars, 0), std::wstring(L"Flatline sets no cap. Set the target in\nthe game's own settings."));
}

// 1.58: a checked sub-option under an unchecked main box drew filled with the
// accent color, as if it were on (only soft-disabled boxes were grayed).
TEST(DisabledCheckBoxesLookOff) {
    auto look = CheckBoxLook(true, false, true);
    CHECK(!look.filled && look.grayed);
    look = CheckBoxLook(false, true, true);
    CHECK(!look.filled && look.grayed);
    look = CheckBoxLook(true, false, false);
    CHECK(look.filled && !look.grayed);
    look = CheckBoxLook(false, false, false);
    CHECK(!look.filled && !look.grayed);
}

TEST(FlickerAppListHidesAndRestoresCommonApps) {
    const std::vector<std::wstring> common{L"xboxpcapp.exe", L"msedge.exe", L"chrome.exe", L"discord.exe"};
    auto all = FlickerAppList(common, L"", L"", {}, 24);
    CHECK_EQ(all.size(), static_cast<size_t>(4));
    // A hidden common app leaves the list; an added one stays; a repeat is dropped.
    auto list = FlickerAppList(common, L"Spotify.exe, chrome.exe", L"msedge.exe, discord.exe", {}, 24);
    CHECK_EQ(list.size(), static_cast<size_t>(3));
    if (list.size() == 3) { CHECK_EQ(list[0], std::wstring(L"xboxpcapp.exe")); CHECK_EQ(list[1], std::wstring(L"chrome.exe")); CHECK_EQ(list[2], std::wstring(L"spotify.exe")); }
    // Still set in the driver: stays listed until it is undone.
    CHECK_EQ(FlickerAppList(common, L"", L"msedge.exe", {L"msedge.exe"}, 24).size(), static_cast<size_t>(4));
    // Hiding everything leaves an empty list; the limit holds.
    CHECK_EQ(FlickerAppList(common, L"", L"xboxpcapp.exe, msedge.exe, chrome.exe, discord.exe", {}, 24).size(), static_cast<size_t>(0));
    CHECK_EQ(FlickerAppList(common, L"a.exe, b.exe", L"", {}, 5).size(), static_cast<size_t>(5));
}

// The sample line beside "Target" under the graph: uneven dashes, the last one cut short, before 2.01.
TEST(SampleLineHasWholeEvenDashesAtEveryScale) {
    for (int percent = 70; percent <= 525; ++percent) {
        const int dash = std::max(2, (4 * percent + 50) / 100), gap = std::max(2, (3 * percent + 50) / 100);
        const auto bars = DashBars(100, 100 + DashedWidth(3, dash, gap), dash, gap);
        CHECK_EQ(bars.size(), size_t{3});
        for (size_t i = 0; i < bars.size(); ++i) {
            CHECK_EQ(bars[i].second - bars[i].first, dash);
            if (i) CHECK_EQ(bars[i].first - bars[i - 1].second, gap);
        }
    }
}

// The overlay's graph tile: its sample beside TARGET ended in half a dash (4K, 2.11).
TEST(OverlaySampleLineHasWholeEvenDashesAtEverySize) {
    for (int em = 8; em <= 200; ++em) {
        const int thick = std::max(2, em / 10), dash = thick * 2;
        const int width = WholeDashesWidth(em * 12 / 10, dash, thick);
        const auto bars = DashBars(0, width, dash, thick);
        CHECK(bars.size() >= 2);
        CHECK_EQ(bars.back().second, width);
        for (const auto& [from, to] : bars) CHECK_EQ(to - from, dash);
        if (bars.size() > 2) CHECK(width <= em * 12 / 10);
    }
}
