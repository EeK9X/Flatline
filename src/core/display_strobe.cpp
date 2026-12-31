#include "core/display_strobe.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <sstream>

namespace spikebuster::core {
namespace {

struct Entry { std::wstring model; DisplayStrobe strobe; };

std::wstring Whole(double value) { return std::to_wstring(std::lround(value)); }


bool GoodModel(const std::wstring& model) {
    return !model.empty() && model.size() <= 16 && std::all_of(model.begin(), model.end(), [](wchar_t c) { return c < 128 && (std::iswalnum(c) || c == L'_'); });
}

int Number(const std::wstring& text, int most) {
    if (text.empty() || text.size() > 4 || !std::all_of(text.begin(), text.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) return -1;
    const int value = std::stoi(text);
    return value <= most ? value : -1;
}

std::vector<Entry> Read(const std::wstring& saved) {
    std::vector<Entry> out;
    std::wistringstream items(saved);
    for (std::wstring item; std::getline(items, item, L',');) {
        item.erase(std::remove(item.begin(), item.end(), L' '), item.end());
        std::wistringstream parts(item);
        std::wstring model, kind, hz;
        std::getline(parts, model, L':');
        std::getline(parts, kind, L':');
        std::getline(parts, hz);
        const int k = Number(kind, 3), rate = Number(hz, 2000);
        if (GoodModel(model) && k > 0 && rate > 0) out.push_back({model, {static_cast<DisplayStrobeKind>(k), rate}});
    }
    return out;
}

} // namespace

DisplayStrobe DisplayStrobeFor(const std::wstring& saved, const std::wstring& model) {
    for (const auto& entry : Read(saved)) if (entry.model == model) return entry.strobe;
    return {};
}

std::wstring WithDisplayStrobe(const std::wstring& saved, const std::wstring& model, const DisplayStrobe& strobe) {
    auto entries = Read(saved);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.model == model; }), entries.end());
    if (strobe.kind != DisplayStrobeKind::None && strobe.hz > 0 && GoodModel(model)) entries.push_back({model, strobe});
    std::wstring out;
    for (const auto& e : entries)
        out += (out.empty() ? L"" : L", ") + e.model + L":" + std::to_wstring(static_cast<int>(e.strobe.kind)) + L":" + std::to_wstring(e.strobe.hz);
    return out;
}

std::wstring DisplayModelCode(const std::wstring& deviceId) {
    const auto first = deviceId.find(L'\\');
    if (first == std::wstring::npos) return {};
    const auto model = deviceId.substr(first + 1, deviceId.find(L'\\', first + 1) - first - 1);
    return GoodModel(model) ? model : std::wstring();
}

StrobeTestShape StrobeTestFor(int width, double hz) {
    // Half the screen a second: fast enough to part the pair, slow enough to follow.
    StrobeTestShape shape;
    shape.step = std::max(4, static_cast<int>(std::lround(width / 2.0 / std::max(hz, 30.0))));
    shape.line = std::max(1, shape.step / 4);
    shape.spacing = std::max(width / 12, shape.step * 8);
    return shape;
}

const wchar_t* DisplayStrobeName(DisplayStrobeKind kind) {
    switch (kind) {
    case DisplayStrobeKind::Backlight: return L"flashing backlight";
    case DisplayStrobeKind::Pulsar: return L"G-SYNC Pulsar";
    case DisplayStrobeKind::BlackFrames: return L"the display's own black frames";
    default: return L"none";
    }
}

std::wstring DisplayStrobeSetupText(DisplayStrobeKind kind, double hz, double topHz) {
    const std::wstring now = hz > 0 ? L" (now " + Whole(hz) + L" Hz)." : std::wstring(L".");
    std::wstring text;
    switch (kind) {
    case DisplayStrobeKind::Pulsar:
        text = L"1. In the monitor's own menu, turn G-SYNC Pulsar on.\n"
               L"2. In the NVIDIA app, turn G-SYNC on for full screen and windowed mode.\n"
               L"3. Use the highest refresh rate" + now +
               L"\n\nFor 60 fps games, use ULMB2 60 Hz instead: turn G-SYNC off, pick 60 Hz in Windows, turn ULMB2 60 Hz on in the monitor's menu and V-SYNC on in the game. It flickers more.";
        break;
    case DisplayStrobeKind::Backlight:
        text = L"1. Turn G-SYNC, FreeSync or Adaptive Sync off.\n"
               L"2. In Windows, pick a refresh rate the flashing works at" + now + L"\n"
               L"3. In the monitor's own menu, turn it on: ULMB, ELMB, DyAc, PureXP, MPRT or Aim Stabilizer.";
        break;
    case DisplayStrobeKind::BlackFrames: {
        text = L"1. Turn G-SYNC, FreeSync or VRR off.\n"
               L"2. In Windows, pick 60 Hz on most TVs, or half the highest rate on most OLED monitors" + now + L"\n"
               L"3. In the display's own menu, turn them on: LED Clear Motion, OLED Motion or ELMB.";
        // The rate they would run at: this one if they can be on now, else the usual one.
        const double flash = hz > 0 && hz <= topHz / 2 * 1.02 ? hz : topHz / 2;
        if (SteadyAsSharpAsBlackFrames(flash, topHz)) text += L"\n\nSteady motion at " + Whole(topHz) + L" Hz is about as sharp here, without the flicker.";
        break;
    }
    default: return {};
    }
    return text + L"\n\nThe display will flash. Don't use it if you have photosensitive epilepsy, or if flicker makes you unwell.";
}

std::wstring DisplayStrobeLine(const DisplayStrobe& strobe) {
    if (strobe.kind == DisplayStrobeKind::None)
        return L"This display's own strobing (ULMB, ELMB, DyAc, Pulsar and others): not set up.";
    return L"This display's own strobing: " + std::wstring(DisplayStrobeName(strobe.kind)) + L", tested at " + std::to_wstring(strobe.hz) + L" Hz.";
}

std::wstring DisplayStrobeRateNote(const DisplayStrobe& strobe, double hz) {
    if (strobe.kind == DisplayStrobeKind::None || strobe.kind == DisplayStrobeKind::Pulsar || hz <= 0 || std::fabs(hz - strobe.hz) <= 1.5) return {};
    return L"The display runs at " + Whole(hz) + L" Hz now and was tested at " + std::to_wstring(strobe.hz) + L" Hz. Go back to that rate, or test it again.";
}

std::wstring PulsarStatusText(double fps, double hz) {
    if (fps <= 0) return L"Ready.";
    const std::wstring draws = L"The game draws " + Whole(fps) + L" fps. ";
    if (fps <= kUlmb60Fps)
        return draws + L"Pulsar turns off below " + std::to_wstring(kPulsarLowFps) + L". For 60 fps games, the guide has a way: ULMB2 60 Hz.";
    if (fps < kPulsarLowFps)
        return draws + L"Pulsar turns off below " + std::to_wstring(kPulsarLowFps) + L". Lower the game's settings to stay above it.";
    if (hz > 0 && fps > hz * 0.985)
        return draws + L"Pick a frame rate limit on the Overview: G-SYNC stops working at the display's top rate.";
    return L"On. " + draws + L"Each frame gets one flash.";
}

std::wstring PulsarDriverText(bool nvidia, bool fixed) {
    if (!nvidia) return L"Pulsar needs an NVIDIA graphics card.";
    if (fixed) return L"Pulsar needs G-SYNC: uncheck this game in G-SYNC > Apps that flicker.";
    return L"G-SYNC stays on for this game, because Pulsar needs it.";
}

} // namespace spikebuster::core
