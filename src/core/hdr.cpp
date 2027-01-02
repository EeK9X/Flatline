#include "core/hdr.h"

#include <algorithm>
#include <cwctype>

namespace spikebuster::core {

namespace {

bool Starts(const std::wstring& s, const wchar_t* prefix) { return s.rfind(prefix, 0) == 0; }
bool Ends(const std::wstring& s, const wchar_t* suffix) {
    const std::wstring tail(suffix);
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// The integer after "key=" in "a=1;key=2097;b=0", or nullopt.
std::optional<long> SettingValue(const std::wstring& text, const std::wstring& key) {
    size_t at = 0;
    while ((at = text.find(key + L"=", at)) != std::wstring::npos) {
        if (at == 0 || text[at - 1] == L';' || text[at - 1] == L' ') {
            size_t pos = at + key.size() + 1;
            long value = 0;
            bool digits = false;
            while (pos < text.size() && text[pos] >= L'0' && text[pos] <= L'9') { value = value * 10 + (text[pos] - L'0'); ++pos; digits = true; }
            if (digits) return value;
        }
        at += key.size();
    }
    return std::nullopt;
}

std::wstring FromUtf8(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        int extra = 0;
        if (c < 0x80) { cp = c; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else { ++i; continue; }
        if (i + static_cast<size_t>(extra) >= s.size()) break;   // Cut-off sequence at the end.
        for (int k = 1; k <= extra; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + static_cast<size_t>(k)]) & 0x3F);
        i += static_cast<size_t>(extra) + 1;
        if (cp >= 0x10000 && sizeof(wchar_t) == 2) {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::iswspace(s[a])) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// The cells of a Markdown table row "| a | b |".
std::vector<std::wstring> Cells(const std::wstring& line) {
    std::vector<std::wstring> cells;
    std::wstring cell;
    bool started = false;
    for (wchar_t ch : line) {
        if (ch == L'|') {
            if (started) cells.push_back(Trim(cell));
            cell.clear();
            started = true;
        } else {
            cell.push_back(ch);
        }
    }
    return cells;
}

// Link text and images removed: "[![x](img)](url) Name [a](b)" -> "Name a".
std::wstring PlainText(const std::wstring& cell) {
    std::wstring out;
    for (size_t i = 0; i < cell.size(); ++i) {
        const wchar_t ch = cell[i];
        if (ch == L'!' && i + 1 < cell.size() && cell[i + 1] == L'[') {
            // An image: skip "![...](...)".
            size_t close = cell.find(L"](", i);
            size_t end = close == std::wstring::npos ? std::wstring::npos : cell.find(L')', close);
            if (end == std::wstring::npos) break;
            i = end;
            continue;
        }
        if (ch == L'[' || ch == L']' || ch == L'*' || ch == L'`') continue;
        if (ch == L'(' && i > 0 && cell[i - 1] == L']') {
            size_t end = cell.find(L')', i);
            if (end == std::wstring::npos) break;
            i = end;
            continue;
        }
        if (ch == L'<') {   // <br> and other tags.
            size_t end = cell.find(L'>', i);
            if (end == std::wstring::npos) break;
            out.push_back(L' ');
            i = end;
            continue;
        }
        out.push_back(ch);
    }
    return Trim(out);
}

std::wstring FirstLink(const std::wstring& line) {
    size_t at = 0;
    while ((at = line.find(L"](https://", at)) != std::wstring::npos) {
        const size_t start = at + 2;
        size_t end = line.find_first_of(L") ", start);
        if (end == std::wstring::npos) end = line.size();
        const auto url = line.substr(start, end - start);
        // Badge images are not links to follow.
        if (url.find(L"img.shields.io") == std::wstring::npos) return url;
        at = end;
    }
    return {};
}

// Every link target in a line ("](https://...)"), badge images left out.
std::vector<std::wstring> AllLinks(const std::wstring& line) {
    std::vector<std::wstring> links;
    size_t at = 0;
    while ((at = line.find(L"](https://", at)) != std::wstring::npos) {
        const size_t start = at + 2;
        size_t end = line.find_first_of(L") ", start);
        if (end == std::wstring::npos) end = line.size();
        auto url = line.substr(start, end - start);
        if (url.find(L"img.shields.io") == std::wstring::npos) links.push_back(std::move(url));
        at = end;
    }
    return links;
}

std::wstring Lower(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

bool HasWord(const std::wstring& lower, const std::wstring& word) {
    for (size_t at = lower.find(word); at != std::wstring::npos; at = lower.find(word, at + 1)) {
        const bool before = at == 0 || !std::iswalpha(lower[at - 1]);
        const size_t after = at + word.size();
        if (before && (after >= lower.size() || !std::iswalpha(lower[after]) || lower.compare(after, 2, L"ne") == 0)) return true;   // "ban", "banned"
    }
    return false;
}

// A note worth showing: online bans or anti-cheat.
std::wstring WarningFrom(const std::wstring& note) {
    std::wstring text = Trim(note);
    const auto lower = Lower(text);
    if (!HasWord(lower, L"ban") && lower.find(L"anti-cheat") == std::wstring::npos && lower.find(L"anticheat") == std::wstring::npos) return {};
    // Plain, printable text, one line, at most 160 characters.
    std::wstring clean;
    for (wchar_t ch : text) {
        if (ch < 0x20 || ch == 0x7f || (ch >= 0x202a && ch <= 0x202e) || (ch >= 0x2066 && ch <= 0x2069)) ch = L' ';   // Control and bidi characters.
        if (ch == L' ' && !clean.empty() && clean.back() == L' ') continue;
        clean.push_back(ch);
    }
    clean = Trim(clean);
    if (clean.size() > 160) clean = clean.substr(0, 159) + L"…";
    return clean;
}

bool IsSeparatorRow(const std::vector<std::wstring>& cells) {
    for (const auto& c : cells)
        if (!c.empty() && c.find_first_not_of(L":- ") != std::wstring::npos) return false;
    return !cells.empty();
}

} // namespace

HdrSignal DxgiHdrSignal(uint32_t format, int32_t colorSpace, bool hdrDisplay) {
    if (format == kDxgiFormatR16G16B16A16Float) return HdrSignal::Scrgb;
    if (format == kDxgiFormatR10G10B10A2Unorm) {
        if (colorSpace == kDxgiColorSpaceHdr10) return HdrSignal::Hdr10;
        if (colorSpace == kColorSpaceUnknown) return hdrDisplay ? HdrSignal::Hdr10 : HdrSignal::Sdr;
        return HdrSignal::Sdr;
    }
    return format == 0 ? HdrSignal::Unknown : HdrSignal::Sdr;
}

bool HdrSignalGuessed(uint32_t format, int32_t colorSpace, bool hdrDisplay) {
    return format == kDxgiFormatR10G10B10A2Unorm && colorSpace == kColorSpaceUnknown && hdrDisplay;
}

int MotionEncodingFor(HdrSignal signal) {
    switch (signal) {
    case HdrSignal::Scrgb: return 1;
    case HdrSignal::Hdr10: return 2;
    default: return 0;
    }
}

std::wstring HdrSignalLabel(HdrSignal signal) {
    switch (signal) {
    case HdrSignal::Sdr: return L"SDR";
    case HdrSignal::Scrgb: return L"HDR (scRGB)";
    case HdrSignal::Hdr10: return L"HDR10";
    default: return L"not seen yet";
    }
}

std::optional<HdrTool> HdrToolFromModule(const std::wstring& fileLower) {
    if (fileLower == L"specialk64.dll" || fileLower == L"specialk32.dll") return HdrTool::SpecialK;
    if (!IsReshadeAddonName(fileLower)) return std::nullopt;
    if (Starts(fileLower, L"renodx")) return HdrTool::RenoDx;
    if (Starts(fileLower, L"luma")) return HdrTool::Luma;
    if (Starts(fileLower, L"autohdr")) return HdrTool::AutoHdrAddon;
    return std::nullopt;
}

bool IsReshadeAddonName(const std::wstring& fileLower) { return Ends(fileLower, L".addon64") || Ends(fileLower, L".addon32") || Ends(fileLower, L".addon"); }

std::wstring HdrToolName(HdrTool tool) {
    switch (tool) {
    case HdrTool::RenoDx: return L"RenoDX";
    case HdrTool::Luma: return L"Luma";
    case HdrTool::AutoHdrAddon: return L"the AutoHDR add-on";
    case HdrTool::SpecialK: return L"Special K";
    }
    return {};
}

bool AutoHdrGlobalOn(const std::wstring& globalSettings) {
    const auto value = SettingValue(globalSettings, L"AutoHDREnable");
    return value && (*value & 1) != 0;
}

bool AutoHdrForcedFor(const std::wstring& behaviors) {
    const auto value = SettingValue(behaviors, L"BufferUpgradeOverride");
    return value && *value != 0;
}

std::wstring HdrDisplaySummary(const HdrDisplayFacts& d) {
    if (!d.known || !d.hdrOn) return {};
    std::wstring s;
    const auto add = [&](const wchar_t* name, int nits) {
        if (nits > 0) s += (s.empty() ? L"" : L", ") + std::wstring(name) + L" " + std::to_wstring(nits) + L" nits";
    };
    add(L"Peak", d.peakNits);
    add(L"full screen", d.fullFrameNits);
    add(L"SDR", d.sdrWhiteNits);
    if (d.calibrated >= 0) s += (s.empty() ? L"" : L", ") + std::wstring(d.calibrated == 1 ? L"calibrated" : L"not calibrated");
    if (!s.empty()) s += L".";
    return s;
}

HdrSwitch HdrSwitchFor(const HdrDisplayFacts& d, bool phosphorHdr) {
    HdrSwitch s;
    s.on = d.known && d.hdrOn;
    if (!d.known) return s;
    if (!d.hdrOn && !d.hdrSupported) s.note = L"Windows finds no HDR on this display.";
    else if (phosphorHdr && d.hdrOn) s.note = L"Phosphor has HDR on for this game.";
    else s.enabled = true;
    return s;
}

std::wstring HdrFixIdleText(const HdrGameFacts& g) {
    if (g.madeBy == HdrMadeBy::Flatline) return L"Not needed: Make this game HDR already does this.";
    if (g.madeBy == HdrMadeBy::Phosphor) return L"Not needed: Phosphor already converts this game to HDR.";
    const bool autoHdr = g.autoHdrForced || g.autoHdrGlobal;
    if (autoHdr || g.rtxHdr == 1)
        return std::wstring(autoHdr ? L"Windows Auto HDR" : L"RTX HDR") + L" makes this game's HDR, out of Flatline's reach. Turn it off and use Make this game HDR.";
    return L"Waiting: the game sends SDR. Turn on its HDR setting, or use Make this game HDR.";
}

HdrFixOffer HdrFixOfferFor(const HdrDisplayFacts& d, const HdrGameFacts& g, bool madeHdr) {
    const wchar_t* made = L"Not needed: Make this game HDR already does this.";
    if (g.madeBy == HdrMadeBy::Flatline) return {false, made};
    if (g.madeBy == HdrMadeBy::Phosphor) return {false, L"Not needed: Phosphor already converts this game to HDR."};
    const bool mod = g.tools.count(HdrTool::RenoDx) || g.tools.count(HdrTool::Luma) || g.tools.count(HdrTool::AutoHdrAddon) || g.tools.count(HdrTool::SpecialK);
    if (mod || g.signal == HdrSignal::Hdr10 || g.signal == HdrSignal::Scrgb) return {true, {}};
    if (madeHdr) return {false, made};
    if (g.signal == HdrSignal::Sdr) return {false, L"This game sends SDR. If it has an HDR setting, turn that on first."};
    if (d.known && !d.hdrOn) return {false, L"Windows HDR is off, so this game has no HDR to fix."};
    return {true, {}};
}

std::wstring HdrGameSummary(const HdrGameFacts& g) {
    if (!g.running) return {};
    std::wstring s = L"Output: ";
    switch (g.signal) {
    case HdrSignal::Sdr: s += L"SDR"; break;
    case HdrSignal::Scrgb:
        s += g.madeBy == HdrMadeBy::Flatline ? L"HDR, converted by Flatline" : g.madeBy == HdrMadeBy::Phosphor ? L"HDR, converted by Phosphor" : L"HDR";
        break;
    case HdrSignal::Hdr10: s += g.signalGuessed ? L"HDR10 (probably)" : L"HDR10"; break;
    default: s += L"known once Flatline's limiter runs in it"; break;
    }
    std::vector<std::wstring> on;
    for (HdrTool tool : g.tools) on.push_back(tool == HdrTool::AutoHdrAddon ? std::wstring(L"AutoHDR add-on") : HdrToolName(tool));
    if (g.reshade && !g.tools.count(HdrTool::RenoDx) && !g.tools.count(HdrTool::Luma) && !g.tools.count(HdrTool::AutoHdrAddon)) on.push_back(L"ReShade");
    if (g.rtxHdr == 1) on.push_back(L"RTX HDR");
    if (g.autoHdrForced || g.autoHdrGlobal) on.push_back(L"Windows Auto HDR");
    if (!on.empty()) {
        s += L"\nHDR tools: ";
        for (size_t i = 0; i < on.size(); ++i) s += (i ? L", " : L"") + on[i];
    }
    return s;
}

std::vector<HdrNote> HdrNotes(const HdrDisplayFacts& d, const HdrGameFacts& g) {
    std::vector<HdrNote> warnings, notes;
    const bool mod = g.tools.count(HdrTool::RenoDx) || g.tools.count(HdrTool::Luma) || g.tools.count(HdrTool::AutoHdrAddon) || g.tools.count(HdrTool::SpecialK);
    const bool autoHdr = g.autoHdrForced || g.autoHdrGlobal;
    if (g.running && mod) {
        std::wstring tool;
        for (HdrTool t : g.tools) { tool = HdrToolName(t); break; }
        if (g.rtxHdr == 1 && autoHdr)
            warnings.push_back({L"Turn RTX HDR and Windows Auto HDR off for this game: " + tool + L" already makes it HDR.", true});
        else if (g.rtxHdr == 1)
            warnings.push_back({L"Turn RTX HDR off for this game (NVIDIA app): " + tool + L" already makes it HDR.", true});
        else if (autoHdr)
            warnings.push_back({L"Turn Windows Auto HDR off for this game: " + tool + L" already makes it HDR.", true});
        if (d.known && !d.hdrOn)
            warnings.push_back({L"Turn Windows HDR on, or " + tool + L" can't show HDR.", true});
    } else if (g.running && g.rtxHdr == 1 && autoHdr && g.signal != HdrSignal::Hdr10 && g.signal != HdrSignal::Scrgb) {
        warnings.push_back({L"RTX HDR and Windows Auto HDR are both on for this game. Keep one.", true});
    }
    // 1.58: an SDR game on an HDR display: what can make it HDR, or already does out of the fixes' reach.
    if (g.running && g.signal == HdrSignal::Sdr && d.known && d.hdrOn && !mod) {
        if (autoHdr || g.rtxHdr == 1)
            notes.push_back({std::wstring(autoHdr ? L"Windows Auto HDR" : L"RTX HDR") + L" makes this game's HDR, out of Flatline's reach.", false, true});
        else
            notes.push_back({L"The game sends SDR. Make this game HDR (below) converts it.", false, true});
    }
    if (g.running && g.signalGuessed)
        notes.push_back({L"Restart the game with Flatline running to be sure it's HDR10.", false, true});
    if (d.known && d.hdrOn && d.calibrated == 0)
        notes.push_back({L"Run Windows HDR Calibration once: a TV's own brightness values are often wrong.", false});
    warnings.insert(warnings.end(), notes.begin(), notes.end());
    return warnings;
}

// --- Mod lists ------------------------------------------------------------------

bool IsAllowedModLink(const std::wstring& url) {
    if (url.rfind(L"https://", 0) != 0 || url.size() > 2048) return false;
    const size_t hostStart = 8;
    size_t hostEnd = url.find_first_of(L"/?#", hostStart);
    if (hostEnd == std::wstring::npos) hostEnd = url.size();
    const std::wstring host = Lower(url.substr(hostStart, hostEnd - hostStart));
    if (host.empty() || host.find_first_of(L"@:\\%") != std::wstring::npos) return false;   // No user name, port or tricks.
    for (wchar_t ch : url)
        if (ch <= 0x20 || ch == 0x7f || ch == L'\\' || ch == L'"' || ch == L'<' || ch == L'>') return false;
    auto endsWith = [&](const std::wstring& suffix) { return host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0 && host[host.size() - suffix.size() - 1] == L'.'; };
    return host == L"github.com" || host == L"raw.githubusercontent.com" || host == L"nexusmods.com" || host == L"www.nexusmods.com" ||
           (endsWith(L"github.io") && host.find(L'.') == host.size() - 10);
}

bool IsDownloadLink(const std::wstring& url) {
    std::wstring path = Lower(url.substr(0, url.find_first_of(L"?#")));
    if (path.find(L"/releases/download/") != std::wstring::npos || path.find(L"/releases/latest/download/") != std::wstring::npos) return true;
    for (const wchar_t* ext : {L".zip", L".7z", L".rar", L".addon64", L".addon32", L".addon", L".exe", L".dll", L".msi"}) {
        const std::wstring e = ext;
        if (path.size() > e.size() && path.compare(path.size() - e.size(), e.size(), e) == 0) return true;
    }
    return false;
}

std::vector<HdrMod> ParseHdrModList(const std::string& markdownUtf8, HdrModSource source, const std::wstring& pageUrl) {
    std::vector<HdrMod> mods;
    const std::wstring text = FromUtf8(markdownUtf8);
    std::wstring group, groupLink = pageUrl;
    bool skipGroup = false, wipGroup = false;
    int nameCol = -1, statusCol = -1, notesCol = -1;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        pos = end + 1;
        const std::wstring trimmed = Trim(line);
        if (Starts(trimmed, L"#") && trimmed.size() > 1 && (trimmed[1] == L'#' || trimmed[1] == L' ')) {
            std::wstring heading = trimmed;
            while (!heading.empty() && heading[0] == L'#') heading.erase(0, 1);
            heading = PlainText(Trim(heading));
            std::wstring lower = heading;
            for (auto& ch : lower) ch = static_cast<wchar_t>(std::towlower(ch));
            skipGroup = lower.find(L"deprecated") != std::wstring::npos || lower.find(L"planned") != std::wstring::npos ||
                        lower.find(L"installation") != std::wstring::npos;
            const bool topList = lower == L"list" || lower == L"legend" || lower == L"completed mods" || lower == L"wip mods" ||
                                 lower.find(L"work in progress") != std::wstring::npos;
            group = topList || lower == L"multi-game mods" ? std::wstring() : heading;
            groupLink = FirstLink(trimmed);
            if (groupLink.empty() || !IsAllowedModLink(groupLink) || IsDownloadLink(groupLink)) groupLink = pageUrl;
            wipGroup = lower.find(L"wip") != std::wstring::npos || lower.find(L"work in progress") != std::wstring::npos;
            nameCol = statusCol = notesCol = -1;
            continue;
        }
        if (!Starts(trimmed, L"|")) { if (trimmed.empty()) continue; nameCol = statusCol = notesCol = -1; continue; }
        const auto cells = Cells(trimmed);
        if (IsSeparatorRow(cells)) continue;
        if (nameCol < 0) {   // Header row.
            for (size_t i = 0; i < cells.size(); ++i) {
                std::wstring lower = PlainText(cells[i]);
                for (auto& ch : lower) ch = static_cast<wchar_t>(std::towlower(ch));
                if (lower == L"name" || lower == L"game") nameCol = static_cast<int>(i);
                if (lower == L"status") statusCol = static_cast<int>(i);
                if (lower.find(L"note") != std::wstring::npos) notesCol = static_cast<int>(i);
            }
            if (nameCol < 0) nameCol = 0;
            continue;
        }
        if (skipGroup || static_cast<size_t>(nameCol) >= cells.size()) continue;
        HdrMod mod;
        mod.source = source;
        mod.group = group;
        mod.name = PlainText(cells[static_cast<size_t>(nameCol)]);
        if (mod.name.empty() || HdrModKey(mod.name).empty()) continue;
        const std::wstring status = statusCol >= 0 && static_cast<size_t>(statusCol) < cells.size() ? cells[static_cast<size_t>(statusCol)] : trimmed;
        if (status.find(L"\U0001F4A1") != std::wstring::npos || status.find(L":bulb:") != std::wstring::npos) continue;   // Planned.
        mod.inProgress = wipGroup || status.find(L":construction:") != std::wstring::npos || status.find(L"\U0001F6A7") != std::wstring::npos;
        // 1.50: the mod's page, never a file: a list row can't start a download.
        for (const auto& url : AllLinks(trimmed))
            if (IsAllowedModLink(url) && !IsDownloadLink(url)) { mod.link = url; break; }
        if (mod.link.empty()) mod.link = groupLink;
        if (notesCol >= 0 && static_cast<size_t>(notesCol) < cells.size()) mod.warning = WarningFrom(PlainText(cells[static_cast<size_t>(notesCol)]));
        mods.push_back(std::move(mod));
    }
    return mods;
}

std::wstring HdrModKey(const std::wstring& name) {
    std::wstring key;
    for (wchar_t ch : name) {
        const wchar_t lower = static_cast<wchar_t>(std::towlower(ch));
        if ((lower >= L'a' && lower <= L'z') || (lower >= L'0' && lower <= L'9')) key.push_back(lower);
    }
    if (Starts(key, L"the") && key.size() > 6) key.erase(0, 3);
    return key;
}

namespace {

// Words (runs of letters and digits) in a name: "Final Fantasy VII" has 3.
int WordCount(const std::wstring& name) {
    int words = 0;
    bool in = false;
    for (wchar_t ch : name) {
        const bool alnum = std::iswalnum(ch) != 0;
        if (alnum && !in) ++words;
        in = alnum;
    }
    return words;
}

// A name that may stand for a longer one ("Final Fantasy VII Remake" for "...
// Intergrade"): 6 or more characters, and more than one word unless it's long.
// A single short word ("Content", a Game Pass folder) is too common to go by.
bool PrefixWorthy(const std::wstring& key, const std::wstring& name) { return key.size() >= 6 && (WordCount(name) >= 2 || key.size() >= 10); }

} // namespace

std::vector<HdrMod> MatchHdrMods(const std::vector<HdrMod>& mods, const std::vector<std::wstring>& gameNames) {
    std::vector<std::pair<int, const HdrMod*>> scored;
    std::vector<std::pair<std::wstring, std::wstring>> keys;   // Key, name.
    for (const auto& name : gameNames)
        if (auto key = HdrModKey(name); !key.empty()) keys.emplace_back(std::move(key), name);
    for (const auto& mod : mods) {
        const auto modKey = HdrModKey(mod.name);
        int best = 0;
        for (const auto& [key, name] : keys) {
            if (modKey == key) best = std::max(best, 3);
            else if (modKey.size() < key.size() ? PrefixWorthy(modKey, mod.name) && Starts(key, modKey.c_str())
                                                : PrefixWorthy(key, name) && Starts(modKey, key.c_str()))
                best = std::max(best, 2);
        }
        if (best) scored.push_back({best * 10 + (mod.group.empty() ? 1 : 0), &mod});
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<HdrMod> out;
    for (const auto& s : scored) {
        if (out.size() >= 6) break;
        out.push_back(*s.second);
    }
    return out;
}

std::vector<std::wstring> HdrGameNamesFromPath(const std::wstring& exePath) {
    std::vector<std::wstring> parts;
    std::wstring part;
    for (wchar_t ch : exePath) {
        if (ch == L'\\' || ch == L'/') { if (!part.empty()) parts.push_back(part); part.clear(); }
        else part.push_back(ch);
    }
    if (parts.empty()) return {};   // `part` is the file name.
    std::vector<std::wstring> names;
    // The folder under a games library. Game Pass games sit in XboxGames\<game>\Content.
    // A plain "Games" folder counts only when no store's own library folder is in the path.
    for (int pass = 0; pass < 2 && names.empty(); ++pass) {
        for (size_t i = 0; i + 1 < parts.size(); ++i) {
            const auto lower = Lower(parts[i]);
            const bool library = pass == 0 ? lower == L"common" || lower == L"gog games" || lower == L"epic games" || lower == L"xboxgames" || lower == L"windowsapps"
                                           : lower == L"games";
            if (!library) continue;
            std::wstring name = parts[i + 1];
            // WindowsApps folders are "Publisher.Game_1.0.0.0_x64__id": keep the part before the first underscore.
            if (lower == L"windowsapps") name = name.substr(0, name.find(L'_'));
            names.push_back(name);
            break;
        }
    }
    static const wchar_t* const kGeneric[] = {L"bin", L"binaries", L"win64", L"win32", L"x64", L"x86", L"game", L"retail", L"client",
                                              L"shipping", L"content", L"build", L"release", L"app", L"data"};
    const auto folder = parts.back();
    const auto lowerFolder = Lower(folder);
    bool generic = false;
    for (const wchar_t* g : kGeneric) generic = generic || lowerFolder == g;
    if (!generic && (names.empty() || names.front() != folder)) names.push_back(folder);
    return names;
}

GameEngine DetectGameEngine(const std::wstring& exeName, const std::vector<std::wstring>& siblings) {
    const std::wstring exe = Lower(exeName);
    const std::wstring stem = exe.substr(0, exe.rfind(L'.'));
    for (const auto& s : siblings) {
        const auto lower = Lower(s);
        if (lower == L"unityplayer.dll" || lower == L"gameassembly.dll" || lower == stem + L"_data") return GameEngine::Unity;
    }
    if (Ends(stem, L"-win64-shipping") || Ends(stem, L"-wingdk-shipping") || Ends(stem, L"-win32-shipping")) return GameEngine::Unreal;
    return GameEngine::Unknown;
}

std::vector<HdrMod> EngineHdrMods(GameEngine engine) {
    HdrMod mod;
    mod.source = HdrModSource::RenoDx;
    switch (engine) {
    case GameEngine::Unity:
        mod.name = L"Unity Engine mod for most Unity games";
        mod.link = L"https://github.com/clshortfuse/renodx/wiki/Mods#unity-engine";
        break;
    case GameEngine::Unreal:
        mod.name = L"Unreal Engine mod for most Unreal games";
        mod.link = L"https://github.com/clshortfuse/renodx/wiki/Mods#multi-game-mods";
        break;
    default: return {};
    }
    mod.group = L"engine";
    return {mod};
}

bool IsVulkanOrOpenGlDriver(std::wstring_view fileName) {
    std::wstring name(fileName);
    for (auto& c : name) if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    for (const std::wstring_view prefix : {L"nvoglv", L"atio", L"amdvlk", L"igvk", L"vulkan_"}) if (name.starts_with(prefix)) return true;
    return name.starts_with(L"ig") && name.find(L"icd") != std::wstring::npos;   // Intel's OpenGL: ig9icd64.dll.
}

} // namespace spikebuster::core
