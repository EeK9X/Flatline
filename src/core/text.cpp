#include "text.h"

#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <sstream>

namespace spikebuster::core {

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}

std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t c) { return !std::iswspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

std::vector<std::wstring> SplitList(const std::wstring& list) {
    std::vector<std::wstring> result;
    // Commas, semicolons or one item per line.
    std::wstring item;
    auto flush = [&] {
        item = Lower(Trim(item));
        if (!item.empty()) result.push_back(item);
        item.clear();
    };
    for (wchar_t c : list) {
        if (c == L',' || c == L';' || c == L'\n' || c == L'\r') flush();
        else item += c;
    }
    flush();
    return result;
}

std::wstring RemoveFromList(const std::wstring& list, const std::wstring& item) {
    const auto remove = Lower(Trim(item));
    std::wstring result;
    for (const auto& entry : SplitList(list))
        if (entry != remove) result += (result.empty() ? L"" : L", ") + entry;
    return result;
}

std::vector<std::wstring> MotionFixedToUndo(const std::wstring& listed, const std::vector<std::wstring>& fixed) {
    std::vector<std::wstring> undo;
    for (const auto& exe : SplitList(listed))
        if (std::find(fixed.begin(), fixed.end(), exe) != fixed.end()) undo.push_back(exe);
    return undo;
}

std::vector<std::wstring> FlickerAppList(const std::vector<std::wstring>& common, const std::wstring& added,
                                         const std::wstring& hidden, const std::set<std::wstring>& fixed, size_t max) {
    std::vector<std::wstring> list;
    const auto hiddenItems = SplitList(hidden);
    const auto add = [&](const std::wstring& exe) {
        const auto lower = Lower(Trim(exe));
        if (lower.empty() || list.size() >= max) return;
        for (const auto& item : list) if (item == lower) return;
        list.push_back(lower);
    };
    for (const auto& exe : common)
        if (std::find(hiddenItems.begin(), hiddenItems.end(), Lower(exe)) == hiddenItems.end() || fixed.count(Lower(exe))) add(exe);
    for (const auto& exe : SplitList(added)) add(exe);
    for (const auto& exe : fixed) add(exe);
    return list;
}

bool ParseDimensions(const std::wstring& value, int& width, int& height) {
    const auto split = value.find_first_of(L"xX×");
    if (split == std::wstring::npos) return false;
    try {
        width = std::stoi(Trim(value.substr(0, split)));
        height = std::stoi(Trim(value.substr(split + 1)));
        return width >= 1 && height >= 1 && width <= 32768 && height <= 32768;
    } catch (...) { return false; }
}

namespace {
std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines(1);
    for (wchar_t c : text) {
        if (c == L'\n') lines.emplace_back();
        else lines.back() += c;
    }
    return lines;
}

std::wstring JoinLines(const std::vector<std::wstring>& lines) {
    std::wstring out;
    for (size_t i = 0; i < lines.size(); ++i) out += (i ? L"\n" : L"") + lines[i];
    return out;
}
} // namespace

std::wstring EndSentences(const std::wstring& text) {
    auto lines = SplitLines(text);
    for (auto& line : lines) {
        while (!line.empty() && (line.back() == L' ' || line.back() == L'\r' || line.back() == L'\t')) line.pop_back();
        if (line.empty()) continue;
        const wchar_t last = line.back();
        if (last != L'.' && last != L':' && last != L'?' && last != L'!' && last != L'\u2026') line += L'.';
    }
    return JoinLines(lines);
}

std::wstring BalanceWrap(const std::wstring& text, int maxWidth, const std::function<int(const std::wstring&)>& measure,
                         double shortLast) {
    if (maxWidth <= 0 || !measure) return text;
    auto lines = SplitLines(text);
    std::vector<std::wstring> out;
    for (const auto& line : lines) {
        if (measure(line) <= maxWidth) { out.push_back(line); continue; }
        std::vector<std::wstring> words;
        std::wstring word;
        for (wchar_t c : line) {
            if (c == L' ') { if (!word.empty()) words.push_back(word); word.clear(); }
            else word += c;
        }
        if (!word.empty()) words.push_back(word);
        // Menu paths stay readable: "Settings > Limiter" never breaks before or after the ">".
        for (size_t i = 1; i < words.size();) {
            if (words[i] == L">" && i + 1 < words.size()) {
                words[i - 1] += L" > " + words[i + 1];
                words.erase(words.begin() + static_cast<std::ptrdiff_t>(i), words.begin() + static_cast<std::ptrdiff_t>(i) + 2);
            } else {
                ++i;
            }
        }
        if (words.size() < 2) { out.push_back(line); continue; }
        // A bullet's wrapped lines start under its text: as many spaces as fit the bullet's width.
        std::wstring indent;
        if (line.rfind(L"\u2022 ", 0) == 0) {
            const int bullet = measure(L"\u2022 ");
            while (measure(indent + L" ") <= bullet) indent += L' ';
        }
        const auto wrap = [&](int width) {
            std::vector<std::wstring> wrapped;
            std::wstring current = words[0];
            for (size_t i = 1; i < words.size(); ++i) {
                std::wstring candidate = current + L" " + words[i];
                if (measure(candidate) <= width) current = std::move(candidate);
                else { wrapped.push_back(current); current = indent + words[i]; }
            }
            wrapped.push_back(current);
            return wrapped;
        };
        const auto plain = wrap(maxWidth);
        const size_t count = plain.size();
        if (count < 2 || measure(plain.back()) >= shortLast * maxWidth) {
            for (const auto& part : plain) out.push_back(part);
            continue;
        }
        if (shortLast < 1) {
            // Dialogs (2.15): only as many words move down as the last line needs, so the lines
            // above still fill the width.
            auto best = plain;
            for (int width = maxWidth; measure(best.back()) < shortLast * maxWidth;) {
                int widest = 0;
                for (size_t i = 0; i + 1 < best.size(); ++i) widest = std::max(widest, measure(best[i]));
                width = std::min(width, widest) - 1;
                auto next = width > 0 ? wrap(width) : std::vector<std::wstring>{};
                if (next.empty() || next.size() > count) { best = plain; break; }
                best = std::move(next);
            }
            for (auto& part : best) out.push_back(std::move(part));
            continue;
        }
        // The narrowest width that still needs no more lines: the lines come out even.
        int low = 1, high = maxWidth;
        while (low < high) {
            const int mid = low + (high - low) / 2;
            if (wrap(mid).size() <= count) high = mid;
            else low = mid + 1;
        }
        for (auto& part : wrap(high)) out.push_back(std::move(part));
    }
    return JoinLines(out);
}

CheckLook CheckBoxLook(bool checked, bool partial, bool unavailable) {
    CheckLook look;
    look.filled = (checked || partial) && !unavailable;
    look.grayed = unavailable;
    return look;
}

} // namespace spikebuster::core
