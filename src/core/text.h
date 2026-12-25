// SpikeBuster core: portable text helpers. No Windows headers, so the unit tests
// can build and run on any platform.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace spikebuster::core {

std::wstring Lower(std::wstring value);
std::wstring Trim(std::wstring value);

// Splits a comma-separated list, trims and lower-cases each item, drops empty items.
std::vector<std::wstring> SplitList(const std::wstring& list);
// 1.65: the list without `item` (any case), as SplitList items joined by ", ".
std::wstring RemoveFromList(const std::wstring& list, const std::wstring& item);
// 2.05: going back to Stable ends motion clarity, so the games it set fixed refresh for (`listed`, motionFixedApps) get G-SYNC
// back. `fixed`: every app with fixed refresh now. Apps the user checked in "Apps that flicker" aren't in `listed` and stay.
std::vector<std::wstring> MotionFixedToUndo(const std::wstring& listed, const std::vector<std::wstring>& fixed);

// 1.69: the Apps that flicker list, lower-case, no repeats, at most `max`: the common apps except those
// the user hid, then the apps the user added, then any app the driver still has set (so a hidden or
// removed app stays visible until its setting is undone).
std::vector<std::wstring> FlickerAppList(const std::vector<std::wstring>& common, const std::wstring& added,
                                         const std::wstring& hidden, const std::set<std::wstring>& fixed, size_t max);

// Parses "WIDTHxHEIGHT" (x, X or ×). Accepts 1..32768 for each side.
bool ParseDimensions(const std::wstring& value, int& width, int& height);

// Tooltips (1.53). Every line ends a sentence: a line without . : ? ! or an
// ellipsis at its end gets a period. Trailing spaces are dropped.
std::wstring EndSentences(const std::wstring& text);

// Wraps each line ("\n" separated) that is wider than `maxWidth` into the same
// number of lines a plain wrap gives, but as evenly as possible, so no first line
// is much longer than the next. `measure` returns a string's width. Lines that
// start with a "\u2022 " bullet indent their wrapped lines under the text.
// 1.56: `shortLast` below 1 evens out only lines whose plain wrap would end on a
// line narrower than that share of maxWidth (dialogs: 0.4, a lone word or two);
// other lines keep the plain wrap.
std::wstring BalanceWrap(const std::wstring& text, int maxWidth, const std::function<int(const std::wstring&)>& measure,
                         double shortLast = 1.0);

// 1.58: how a check box draws. Only an available box that is checked (or
// partly checked) is filled with the accent color; an unavailable one draws its
// box and tick in the disabled color, so a sub-option under an unchecked main
// box doesn't look on.
struct CheckLook {
    bool filled = false;    // Accent fill, white tick.
    bool grayed = false;    // Disabled-color border and tick.
};
CheckLook CheckBoxLook(bool checked, bool partial, bool unavailable);

} // namespace spikebuster::core
