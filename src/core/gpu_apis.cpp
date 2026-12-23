#include "core/gpu_apis.h"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace spikebuster::core {

namespace {

constexpr int kDisplayConnected = 0x1, kDisplayMapped = 0x2;   // ADL_DISPLAY_DISPLAYINFO_*
constexpr int kNotifyChill = 1 << 1;                           // ADL_USER_SETTINGS_CHILL_PROFILE
constexpr int kChillLowest = 30, kChillHighest = 300;          // Where the driver gives no limits.

// ADL results: 0 is OK, above it are remarks, below it are errors.
bool Ok(int result) { return result >= 0; }

std::string Fixed(const char* text, size_t size) { return std::string(text, strnlen(text, size)); }
std::wstring Wide(const std::string& text) { return std::wstring(text.begin(), text.end()); }   // Device and card names are ASCII.

// One entry per picture output; a card has several.
std::vector<AdlAdapterInfo> Adapters(const AdlApi& api) {
    int count = 0;
    if (!api.adapterCount || !api.adapterInfo || !Ok(api.adapterCount(api.context, &count)) || count <= 0 || count > 256) return {};
    std::vector<AdlAdapterInfo> all(static_cast<size_t>(count));
    std::memset(all.data(), 0, all.size() * sizeof(AdlAdapterInfo));
    if (!Ok(api.adapterInfo(api.context, all.data(), static_cast<int>(all.size() * sizeof(AdlAdapterInfo))))) return {};
    // ADL gives AMD's vendor number, hex 1002, as decimal 1002.
    std::erase_if(all, [](const AdlAdapterInfo& a) { return !a.present || (a.vendorId != 1002 && a.vendorId != 0x1002); });
    return all;
}

std::vector<AdlAdapterInfo> Cards(const AdlApi& api) {
    std::vector<AdlAdapterInfo> cards;
    for (const auto& a : Adapters(api))
        if (std::none_of(cards.begin(), cards.end(), [&](const auto& c) { return c.bus == a.bus && c.device == a.device && c.function == a.function; })) cards.push_back(a);
    return cards;
}

// Displays in use on this output.
std::vector<int> Displays(const AdlApi& api, const AdlAdapterInfo& adapter) {
    std::vector<int> found;
    int count = 0;
    AdlDisplayInfo* list = nullptr;
    if (!api.displayInfo) return found;
    if (Ok(api.displayInfo(api.context, adapter.index, &count, &list, 0)) && list)
        for (int i = 0; i < count; ++i)
            if ((list[i].infoValue & kDisplayConnected) && (list[i].infoValue & kDisplayMapped) && list[i].id.logicalAdapter == adapter.index)
                found.push_back(list[i].id.logicalIndex);
    if (list && api.release) api.release(list);
    return found;
}

bool ChillSettings(const AdlApi& api, int adapter, AdlChillSettings& settings) {
    settings = {};
    if (!api.chillGet || !api.chillSet) return false;
    int supported = 0, check = 0;
    if (api.chillCaps && Ok(api.chillCaps(api.context, adapter, &supported, &check)) && check && !supported) return false;
    return Ok(api.chillGet(api.context, adapter, &settings));
}

bool HoldsCap(const AdlChillSettings& s, int fps) { return s.enable && s.minFps == fps && s.maxFps == fps; }

}  // namespace

OtherGpu ReadAmd(const AdlApi& api) {
    OtherGpu gpu;
    const auto adapters = Adapters(api);
    if (adapters.empty()) return gpu;
    gpu.vendor = OtherVendor::Amd;
    gpu.name = Wide(Fixed(adapters.front().adapterName, sizeof(adapters.front().adapterName)));
    for (const auto& a : adapters)
        for (int display : Displays(api, a)) {
            OtherDisplay d;
            d.device = Wide(Fixed(a.displayName, sizeof(a.displayName)));
            int current = 0, preferred = 0, minimum = 0, maximum = 0;
            if (api.freeSyncGet && Ok(api.freeSyncGet(api.context, a.index, display, &current, &preferred, &minimum, &maximum)) && maximum > 0) {
                d.supported = true;
                d.on = current != 0;
                d.minHz = minimum / 1e6;
                d.maxHz = maximum / 1e6;
            }
            if (gpu.displays.empty()) gpu.name = Wide(Fixed(a.adapterName, sizeof(a.adapterName)));   // The card that shows the picture.
            gpu.displays.push_back(d);
        }
    for (const auto& card : Cards(api)) {
        AdlChillSettings chill;
        if (!ChillSettings(api, card.index, chill)) continue;
        gpu.chillOn = chill.enable != 0;
        gpu.chillMin = chill.minFps;
        gpu.chillMax = chill.maxFps;
        break;
    }
    return gpu;
}

std::string FormatAmdNotes(const std::vector<AmdNote>& notes) {
    std::ostringstream out;
    for (const auto& n : notes) {
        if (n.kind == AmdNote::Kind::FreeSync) out << "freesync|" << n.card << '|' << n.display << '|' << n.oldValue << '\n';
        else out << "chill|" << n.card << '|' << n.oldValue << '|' << n.oldMin << '|' << n.oldMax << '|' << n.ours << '\n';
    }
    return out.str();
}

std::vector<AmdNote> ParseAmdNotes(const std::string& text) {
    std::vector<AmdNote> notes;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> parts;
        std::istringstream fields(line);
        for (std::string part; std::getline(fields, part, '|');) parts.push_back(part);
        const bool freeSync = parts.size() == 4 && parts[0] == "freesync", chill = parts.size() == 6 && parts[0] == "chill";
        if ((!freeSync && !chill) || parts[1].empty()) continue;
        std::vector<int> numbers;
        try { for (size_t i = 2; i < parts.size(); ++i) numbers.push_back(std::stoi(parts[i])); } catch (...) { continue; }
        AmdNote n;
        n.card = parts[1];
        if (freeSync) { n.display = numbers[0]; n.oldValue = numbers[1]; }
        else { n.kind = AmdNote::Kind::Chill; n.oldValue = numbers[0]; n.oldMin = numbers[1]; n.oldMax = numbers[2]; n.ours = numbers[3]; }
        notes.push_back(n);
    }
    return notes;
}

bool AmdSwitches::Save(std::wstring& error) {
    if (save_(FormatAmdNotes(notes_))) return true;
    error = L"Flatline couldn't save its note of the AMD settings, so nothing was changed.";
    return false;
}

bool AmdSwitches::WriteChill(int adapter, const AdlChillSettings& from, AdlChillSettings to, AdlErrorReason& reason) {
    const AdlChillChanges changes{0, from.enable != to.enable, from.minFps != to.minFps, from.maxFps != to.maxFps};
    reason = {};
    if (!Ok(api_.chillSet(api_.context, adapter, to, changes, &reason))) return false;
    if (api_.settingsNotify) api_.settingsNotify(api_.context, adapter, kNotifyChill, 1);   // Running games take it over.
    return true;
}

bool AmdSwitches::SetCap(int fps, std::wstring& error) {
    bool any = false;
    error = L"This AMD card or driver has no Radeon Chill, so Flatline can't set a driver cap.";
    for (const auto& card : Cards(api_)) {
        AdlChillSettings now;
        if (!ChillSettings(api_, card.index, now)) continue;
        const std::string id = Fixed(card.udid, sizeof(card.udid));
        auto note = std::find_if(notes_.begin(), notes_.end(), [&](const AmdNote& n) { return n.kind == AmdNote::Kind::Chill && n.card == id; });
        if (HoldsCap(now, fps) && (note == notes_.end() || note->ours == fps)) { any = true; continue; }
        const int low = now.maxLimit > 0 ? now.minLimit : kChillLowest, high = now.maxLimit > 0 ? now.maxLimit : kChillHighest;
        if (fps < low || fps > high) {
            error = L"Radeon Chill can hold " + std::to_wstring(low) + L" to " + std::to_wstring(high) + L" fps, not " + std::to_wstring(fps) + L".";
            continue;
        }
        const auto before = notes_;
        if (note == notes_.end()) notes_.push_back({AmdNote::Kind::Chill, id, 0, now.enable, now.minFps, now.maxFps, fps});
        else note->ours = fps;
        if (!Save(error)) { notes_ = before; return any; }
        AdlChillSettings wanted = now, after;
        wanted.enable = 1; wanted.minFps = wanted.maxFps = fps;
        AdlErrorReason reason;
        const bool written = WriteChill(card.index, now, wanted, reason);
        if (written && ChillSettings(api_, card.index, after) && HoldsCap(after, fps)) { any = true; continue; }
        error = reason.antiLag || reason.boost ? L"The AMD driver refused the cap: turn off Radeon Anti-Lag and Radeon Boost in AMD Software, then try again."
                                               : L"The AMD driver didn't take the cap.";
        // Half taken: put the values from before this call back, and the note with them.
        AdlErrorReason ignored;
        if (!written || WriteChill(card.index, wanted, now, ignored)) { notes_ = before; std::wstring unused; Save(unused); }
    }
    if (any) error.clear();
    return any;
}

bool AmdSwitches::FreeSyncOff(const std::wstring& device, bool& changed, std::wstring& error) {
    changed = false;
    bool found = false, ok = true;
    if (!api_.freeSyncGet || !api_.freeSyncSet) { error = L"This AMD driver doesn't let Flatline switch FreeSync."; return false; }
    for (const auto& a : Adapters(api_)) {
        if (Wide(Fixed(a.displayName, sizeof(a.displayName))) != device) continue;
        for (int display : Displays(api_, a)) {
            int current = 0, preferred = 0, minimum = 0, maximum = 0;
            if (!Ok(api_.freeSyncGet(api_.context, a.index, display, &current, &preferred, &minimum, &maximum))) continue;
            found = true;
            if (!current) continue;   // Off already.
            const auto before = notes_;
            const std::string id = Fixed(a.udid, sizeof(a.udid));
            std::erase_if(notes_, [&](const AmdNote& n) { return n.kind == AmdNote::Kind::FreeSync && n.card == id && n.display == display; });
            notes_.push_back({AmdNote::Kind::FreeSync, id, display, current});
            if (!Save(error)) { notes_ = before; return false; }
            if (Ok(api_.freeSyncSet(api_.context, a.index, display, 0, 0))) { changed = true; continue; }
            error = L"The AMD driver didn't turn FreeSync off.";
            ok = false;
            notes_ = before;
            std::wstring unused;
            Save(unused);
        }
    }
    if (!found) { error = L"No FreeSync display found where the app is."; return false; }
    return ok;
}

bool AmdSwitches::Restore(AmdNote::Kind kind, std::wstring& error) {
    if (std::none_of(notes_.begin(), notes_.end(), [&](const AmdNote& n) { return n.kind == kind; })) return true;
    const auto adapters = Adapters(api_);
    if (adapters.empty()) { error = L"The AMD driver didn't answer, so its settings aren't back yet."; return false; }
    std::vector<AmdNote> left;
    for (const auto& n : notes_) {
        // One card has an entry per output, and they may share the id: take the one the display is on.
        auto card = adapters.end();
        bool displayThere = false;
        for (auto a = adapters.begin(); a != adapters.end() && n.kind == kind && !displayThere; ++a) {
            if (Fixed(a->udid, sizeof(a->udid)) != n.card) continue;
            card = a;
            const auto displays = kind == AmdNote::Kind::FreeSync ? Displays(api_, *a) : std::vector<int>{n.display};
            displayThere = std::find(displays.begin(), displays.end(), n.display) != displays.end();
        }
        bool done = true;
        if (n.kind != kind) done = false;
        else if (card == adapters.end()) done = true;   // That card is gone, and its setting with it.
        else if (!displayThere) done = false;   // The screen is off or unplugged: later.
        else if (kind == AmdNote::Kind::FreeSync) {
            int current = 0, preferred = 0, minimum = 0, maximum = 0;
            done = Ok(api_.freeSyncGet(api_.context, card->index, n.display, &current, &preferred, &minimum, &maximum));
            if (done && !current) done = Ok(api_.freeSyncSet(api_.context, card->index, n.display, n.oldValue, 0));
        } else {
            AdlChillSettings now;
            done = ChillSettings(api_, card->index, now);   // Not read: the note stays for the next try.
            if (done && HoldsCap(now, n.ours)) {
                AdlChillSettings old = now;
                old.enable = n.oldValue; old.minFps = n.oldMin; old.maxFps = n.oldMax;
                AdlErrorReason reason;
                done = WriteChill(card->index, now, old, reason);
            }
        }
        if (!done) left.push_back(n);
    }
    notes_ = left;
    std::wstring unsaved;
    Save(unsaved);
    if (std::any_of(notes_.begin(), notes_.end(), [&](const AmdNote& n) { return n.kind == kind; })) {
        error = kind == AmdNote::Kind::FreeSync ? L"The AMD driver didn't turn FreeSync back on. Turn it on in AMD Software."
                                                : L"The AMD driver didn't take back the Radeon Chill setting. Check it in AMD Software.";
        return false;
    }
    return true;
}

OtherGpu ReadIntel(const CtlApi& api, const std::wstring& name) {
    OtherGpu gpu;
    if (!api.devices || !api.outputs || !api.arcMonitor || !api.arcProfile) return gpu;
    auto list = [](auto call, void* from) {
        uint32_t count = 0;
        std::vector<void*> handles;
        if (call(from, &count, nullptr) != 0 || !count || count > 64) return handles;
        handles.resize(count);
        if (call(from, &count, handles.data()) != 0) handles.clear();
        else handles.resize(std::min<size_t>(count, handles.size()));
        return handles;
    };
    for (void* device : list(api.devices, api.handle)) {
        if (gpu.vendor == OtherVendor::None) { gpu.vendor = OtherVendor::Intel; gpu.name = name; }
        for (void* output : list(api.outputs, device)) {
            CtlArcMonitor monitor{};
            monitor.size = sizeof(monitor);
            if (api.arcMonitor(output, &monitor) != 0) continue;   // An output with no screen on it.
            OtherDisplay d;
            d.supported = monitor.supported && monitor.maxHz > 0;
            CtlArcProfile profile{};
            profile.size = sizeof(profile);
            if (d.supported) {
                d.minHz = monitor.minHz; d.maxHz = monitor.maxHz;
                if (api.arcProfile(output, &profile) == 0) d.arcProfile = profile.profile;
                d.on = d.arcProfile != kArcSyncOff;
            }
            gpu.displays.push_back(d);
        }
    }
    return gpu;
}

}  // namespace spikebuster::core
