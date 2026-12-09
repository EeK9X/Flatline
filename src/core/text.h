// SpikeBuster core: portable text helpers. No Windows headers, so the unit tests
// can build and run on any platform.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace spikebuster::core {

std::wstring Lower(std::wstring value);
std::wstring Trim(std::wstring value);

// Splits a comma-separated list, trims and lower-cases each item, drops empty items.
std::vector<std::wstring> SplitList(const std::wstring& list);

// Parses "WIDTHxHEIGHT" (x, X or ×). Accepts 1..32768 for each side.
bool ParseDimensions(const std::wstring& value, int& width, int& height);

// Tooltips (1.53). Every line ends a sentence: a line without . : ? ! or an
// ellipsis at its end gets a period. Trailing spaces are dropped.
std::wstring EndSentences(const std::wstring& text);

// Wraps each line ("\n" separated) that is wider than `maxWidth` into the same
// number of lines a plain wrap gives, but as evenly as possible, so no first line
// is much longer than the next. `measure` returns a string's width. Lines that
// start with a "\u2022 " bullet indent their wrapped lines under the text.
std::wstring BalanceWrap(const std::wstring& text, int maxWidth, const std::function<int(const std::wstring&)>& measure);

} // namespace spikebuster::core
