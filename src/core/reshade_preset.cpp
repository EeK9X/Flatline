#include "reshade_preset.h"

#include "core/sdr_hdr.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <string>

namespace spikebuster::core {

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// One effect's values (upper-case keys as written; ReShade keeps the uniform's name).
using Values = std::map<std::string, std::string>;

struct Parsed {
    std::vector<std::string> techniques;            // Lower-case "name@file.fx" or "name".
    std::map<std::string, Values> sections;         // Lower-case file name -> values.
};

Parsed Parse(std::string_view text) {
    Parsed p;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    std::string section;   // Empty: ReShade's own lines.
    while (!text.empty()) {
        const size_t end = text.find_first_of("\r\n");
        std::string_view line = Trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[') {
            const size_t close = line.find(']');
            std::string name = Lower(Trim(line.substr(1, close == std::string_view::npos ? std::string_view::npos : close - 1)));
            // A section may carry a folder: keep the file name only.
            const size_t slash = name.find_last_of("\\/");
            if (slash != std::string::npos) name = name.substr(slash + 1);
            section = name;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key(Trim(line.substr(0, eq)));
        const std::string_view value = Trim(line.substr(eq + 1));
        if (section.empty()) {
            if (Lower(key) == "techniques") {
                std::string_view list = value;
                while (!list.empty()) {
                    const size_t comma = list.find(',');
                    const auto item = Trim(list.substr(0, comma));
                    if (!item.empty()) p.techniques.push_back(Lower(item));
                    list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
                }
            }
            continue;
        }
        p.sections[section][key] = std::string(value);
    }
    return p;
}

// A setting the effect has: its name in the preset, its default, its label.
struct Known { const char* key; double def; const wchar_t* label; };

// AdvancedAutoHDR.fx (Pumbo): every user setting.
constexpr Known kPumbo[] = {
    {"IN_COLOR_SPACE", 2, L"Input color space"},
    {"OUTPUT_WHITE_LEVEL_NITS", 80, L"Output paper white"},
    {"OUT_OF_GAMUT_COLORS_BEHAVIOUR", 0, L"Out of gamut colors"},
    {"OUT_COLOR_SPACE", 0, L"Output color space"},
    {"FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE", 0, L"Fix sRGB / gamma 2.2 mismatch"},
    {"SOURCE_HDR_WHITE_LEVEL_NITS", 80, L"Source HDR paper white"},
    {"HDR_TONEMAP", 0, L"HDR tonemap"},
    {"HDR_SOURCE_PEAK_WHITE", 0, L"Source peak brightness"},
    {"HDR_PEAK_WHITE", 750, L"HDR display peak brightness"},
    {"HDR_HIGHLIGHTS_SHOULDER_START_ALPHA", 0.5, L"Tonemap shoulder start"},
    {"AUTO_HDR_METHOD", 0, L"Auto HDR method"},
    {"AUTO_HDR_SHOULDER_START_ALPHA", 0, L"Auto HDR shoulder start"},
    {"AUTO_HDR_MAX_NITS", 400, L"Auto HDR target brightness"},
    {"AUTO_HDR_SHOULDER_POW", 2.5, L"Auto HDR shoulder pow"},
    {"INVERSE_TONEMAP_METHOD", 0, L"Inverse tone mapping"},
    {"TONEMAPPER_WHITE_LEVEL", 2, L"Inverse tonemapper white level"},
    {"INVERSE_TONEMAP_COLOR_CONSERVATION", 0, L"Inverse tonemap color conservation"},
    {"BLACK_FLOOR_LUMINANCE", 0, L"Black floor"},
    {"SHADOW_TUNING", 1, L"Shadow"},
    {"HIGHLIGHT_SATURATION", 1, L"Highlight saturation"},
    {"EXTRA_HDR_SATURATION", 0, L"Extra HDR saturation"},
};

// RenoFXHDRToolkit.fx: every user setting (the HDR menu).
constexpr Known kRenoFx[] = {
    {"INPUT_TRANSFER", 0, L"Input Transfer"},
    {"INPUT_SCALING_NITS", 100, L"Input Scaling"},
    {"MAX_INPUT_WHITE_NITS", 100, L"Input Peak Nits"},
    {"OUTPUT_TRANSFER", 0, L"Output Transfer"},
    {"GAME_BRIGHTNESS_NITS", 100, L"Game Brightness"},
    {"TONEMAP_PEAK_NITS", 1000, L"Output Peak Nits"},
    {"GAMMA_CORRECTION", 1, L"SDR EOTF Emulation"},
    {"SHOW_PEAK_BRIGHTNESS", 0, L"Show Estimated Peak"},
    {"SEPARATE_SCENE_UI_SCALING", 0, L"RenoDX Pipeline Insert"},
    {"UI_BRIGHTNESS_NITS", 100, L"UI Brightness"},
    {"PIPELINE_DEBUG_VIEW", 0, L"Pipeline Debug View"},
    {"HDR_BOOST", 1, L"HDR Boost"},
    {"HDR_BOOST_START", 0.15, L"HDR Boost Start"},
    {"HDR_BOOST_RAMP_INTENSITY", 1, L"Ramp Intensity"},
    {"HDR_BOOST_GAMUT_EXPANSION", 50, L"Gamut Expansion"},
    {"HDR_BOOST_APL_LIMITER", 1, L"APL Limiter"},
    {"HANS_MODE", 0, L"Highlight Analysis"},
    {"HANS_SIZE", 24, L"Highlight Size"},
    {"HANS_LOCAL_CONTRAST_THRESHOLD", 0.25, L"Local Contrast Threshold"},
    {"HANS_STRENGTH", 100, L"Analysis Strength"},
    {"HANS_FLOOR", 20, L"Non-Highlight Boost"},
    {"HANS_RESPONSE_GAMMA", 1, L"Map Response"},
    {"HANS_DEBUG_VIEW", 0, L"Highlight Analysis Debug View"},
    {"HIGHLIGHTS", 50, L"Highlights"},
    {"HIGHLIGHT_CONTRAST", 50, L"Highlight Contrast"},
    {"CONTRAST", 50, L"Contrast"},
    {"SHADOW_CONTRAST", 50, L"Shadow Contrast"},
    {"SHADOWS", 50, L"Shadows"},
    {"FLARE", 0, L"Flare"},
    {"SATURATION", 50, L"Saturation"},
    {"HIGHLIGHT_SATURATION", 50, L"Highlight Saturation"},
    {"BLOWOUT", 0, L"Blowout"},
    {"COLOR_TEMPERATURE_KELVIN", 6500, L"White Point"},
    {"GRADING_MID_GRAY", 0.18, L"Mid Gray"},
    {"TONEMAP_ENABLED", 2, L"Tone Mapper"},
    {"GAMUT_COMPRESSION_ENABLED", 1, L"Gamut Compression"},
    {"HDR_BOOST_SPACE", 3, L"Inverse Tone Mapping Working Space"},
    {"GRADING_SPACE", 3, L"Grading Working Space"},
    {"TONEMAP_SPACE", 3, L"Tone Map Working Space"},
    {"GAMMA_CORRECTION_WORKING_SPACE", 0, L"Gamma Correction Working Space"},
    {"SATURATION_SPACE", 0, L"Saturation Space"},
};

// The effect's values with their defaults filled in.
class Reader {
public:
    template <size_t N>
    Reader(const Values& values, const Known (&known)[N]) : m_values(values), m_known(known), m_count(N) {}

    double Get(const char* key) const {
        if (auto v = Find(key)) return *v;
        for (size_t i = 0; i < m_count; ++i)
            if (std::string_view(m_known[i].key) == key) return m_known[i].def;
        return 0;
    }
    int Int(const char* key) const { return static_cast<int>(std::lround(Get(key))); }

    // Settings set away from their default that Flatline didn't use.
    std::vector<std::wstring> Unused(std::initializer_list<const char*> used) const {
        std::vector<std::wstring> out;
        for (size_t i = 0; i < m_count; ++i) {
            const Known& k = m_known[i];
            if (std::find_if(used.begin(), used.end(), [&](const char* u) { return std::string_view(u) == k.key; }) != used.end()) continue;
            const auto v = Find(k.key);
            if (v && std::fabs(*v - k.def) > 1e-6 * std::max(1.0, std::fabs(k.def))) out.emplace_back(k.label);
        }
        return out;
    }

private:
    const double* Find(const char* key) const {
        const auto it = m_values.find(key);
        if (it == m_values.end()) return nullptr;
        // Vectors are comma separated: the first value.
        const std::string text = it->second.substr(0, it->second.find(','));
        char* end = nullptr;
        m_scratch = std::strtod(text.c_str(), &end);
        if (end == text.c_str()) return nullptr;
        return &m_scratch;
    }

    const Values& m_values;
    const Known* m_known;
    size_t m_count;
    mutable double m_scratch = 0;
};

std::wstring Nits(double v) { return std::to_wstring(static_cast<int>(std::lround(v))) + L" nits"; }

int ClampNits(double v) { return static_cast<int>(std::lround(std::clamp(v, static_cast<double>(kSdrHdrMinPeakNits), 10000.0))); }

const wchar_t* OnOff(bool on) { return on ? L"on" : L"off"; }

void AddUnused(PresetImport& out, std::vector<std::wstring> unused) {
    for (auto& u : unused) out.skipped.push_back(std::move(u));
}

// The fixes for a game with its own HDR.
void SetHdrFix(PresetImport& out, bool blackFloor, bool tonemap, double peakNits, double brightnessPct) {
    out.hdrGame = true;
    out.hdrBlackFloor = blackFloor;
    out.hdrTonemap = tonemap;
    out.hdrPeakNits = tonemap ? ClampNits(peakNits) : 0;
    out.hdrBrightness = static_cast<int>(std::lround(std::clamp(brightnessPct, 50.0, 200.0) / 5.0) * 5);
    out.hdrFix = blackFloor || tonemap || out.hdrBrightness != 100;
    out.changes = true;
    out.applied.push_back(std::wstring(L"Fix this game's HDR: ") + OnOff(out.hdrFix));
    out.applied.push_back(std::wstring(L"Deeper blacks (gamma 2.2): ") + OnOff(blackFloor));
    out.applied.push_back(std::wstring(L"Fit highlights to the display: ") + OnOff(tonemap) + (tonemap ? L", brightest highlights " + Nits(out.hdrPeakNits) : L""));
    out.applied.push_back(L"Overall brightness: " + std::to_wstring(out.hdrBrightness) + L"%");
    if (std::fabs(brightnessPct - out.hdrBrightness) > 2.5)
        out.note = L"Its brightness is outside Flatline's 50% to 200%, so the nearest value was used.";
}

// SDR to HDR for an SDR game.
void SetSdrHdr(PresetImport& out, double peakNits, bool srgb) {
    out.sdrHdr = true;
    out.sdrHdrPeakNits = ClampNits(peakNits);
    out.sdrHdrSrgb = srgb;
    out.changes = true;
    out.applied.push_back(L"Make this game HDR: on");
    out.applied.push_back(L"Brightest highlights: " + Nits(out.sdrHdrPeakNits));
    out.applied.push_back(std::wstring(L"Lighter shadows (sRGB curve): ") + OnOff(srgb));
}

void ImportPumbo(const Reader& r, PresetImport& out) {
    const int in = r.Int("IN_COLOR_SPACE");
    if (in == 4 || in == 5) {   // scRGB or HDR10: the game has its own HDR.
        const double source = std::max(1.0, r.Get("SOURCE_HDR_WHITE_LEVEL_NITS"));
        SetHdrFix(out, r.Int("FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE") != 0, r.Int("HDR_TONEMAP") != 0, r.Get("HDR_PEAK_WHITE"),
                  100.0 * r.Get("OUTPUT_WHITE_LEVEL_NITS") / source);
        // 1.50: "Input HDR peak white level" is the game's own peak (0: not set).
        const double gamePeak = r.Get("HDR_SOURCE_PEAK_WHITE");
        if (out.hdrTonemap && gamePeak >= 100) {
            out.hdrGamePeakNits = static_cast<int>(std::lround(std::min(gamePeak, 10000.0)));
            out.applied.push_back(L"Game's peak brightness: " + Nits(out.hdrGamePeakNits));
        }
        AddUnused(out, r.Unused({"IN_COLOR_SPACE", "OUT_COLOR_SPACE", "FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE", "HDR_TONEMAP", "HDR_PEAK_WHITE",
                                 "OUTPUT_WHITE_LEVEL_NITS", "SOURCE_HDR_WHITE_LEVEL_NITS", "HDR_SOURCE_PEAK_WHITE"}));
        return;
    }
    if (r.Int("AUTO_HDR_METHOD") == 0 || r.Get("AUTO_HDR_SHOULDER_START_ALPHA") >= 1.0) {
        out.note = r.Int("INVERSE_TONEMAP_METHOD") != 0
                       ? L"This preset makes HDR with inverse tone mapping only, which Flatline doesn't have. Nothing was changed."
                       : L"Auto HDR is set to None in this preset, so it doesn't make the game HDR. Nothing was changed.";
        return;
    }
    // Auto (SDR) and sRGB decode with the sRGB curve; gamma 2.4 has no match.
    SetSdrHdr(out, r.Get("AUTO_HDR_MAX_NITS"), in == 0 || in == 1);
    // 1.51: "By luminance and max channel" (6) and "By max channel" (5) match Bright colors.
    const int method = r.Int("AUTO_HDR_METHOD");
    out.sdrHdrHighlights = method == 5 || method == 6 ? 2 : 1;
    out.applied.push_back(std::wstring(L"Highlights: ") + (out.sdrHdrHighlights == 2 ? L"Brighter highlights and colors" : L"Brighter highlights"));
    if (in == 3) out.skipped.push_back(L"Input color space gamma 2.4 (Flatline uses gamma 2.2)");
    AddUnused(out, r.Unused({"IN_COLOR_SPACE", "OUT_COLOR_SPACE", "AUTO_HDR_METHOD", "AUTO_HDR_MAX_NITS"}));
}

void ImportRenoFx(const Reader& r, PresetImport& out) {
    const int in = r.Int("INPUT_TRANSFER");
    const double boost = r.Get("HDR_BOOST");
    const bool boosts = boost > 1.0 + 1e-6;
    // Auto follows the buffer ReShade saw: HDR Boost above 1x is for an SDR game.
    if (in == 5 || in == 6 || (in == 0 && !boosts)) {
        const double input = std::max(1.0, r.Get("INPUT_SCALING_NITS"));
        SetHdrFix(out, r.Int("GAMMA_CORRECTION") != 0, r.Int("TONEMAP_ENABLED") != 0, r.Get("TONEMAP_PEAK_NITS"),
                  100.0 * r.Get("GAME_BRIGHTNESS_NITS") / input);
        AddUnused(out, r.Unused({"INPUT_TRANSFER", "OUTPUT_TRANSFER", "GAMMA_CORRECTION", "TONEMAP_ENABLED", "TONEMAP_PEAK_NITS",
                                 "GAME_BRIGHTNESS_NITS", "INPUT_SCALING_NITS"}));
        return;
    }
    if (!boosts) {
        out.note = L"HDR Boost is 1x in this preset, so it doesn't make the game HDR. Nothing was changed.";
        return;
    }
    // HDR Boost is how far above the game's white its brightest parts go.
    double peak = boost * r.Get("GAME_BRIGHTNESS_NITS");
    if (r.Int("TONEMAP_ENABLED") != 0) peak = std::min(peak, r.Get("TONEMAP_PEAK_NITS"));
    // SDR EOTF Emulation (gamma 2.2, on by default) replaces the sRGB curve.
    const bool srgb = (in == 0 || in == 2) && r.Int("GAMMA_CORRECTION") == 0;
    SetSdrHdr(out, peak, srgb);
    out.setLimit = true;
    out.sdrHdrLimit = r.Int("HDR_BOOST_APL_LIMITER") != 0;
    out.applied.push_back(std::wstring(L"Limit bright scenes: ") + OnOff(out.sdrHdrLimit));
    if (in == 4) out.skipped.push_back(L"Input Transfer BT.1886 (Flatline uses gamma 2.2)");
    if (in == 1) out.skipped.push_back(L"Input Transfer Linear (Flatline uses gamma 2.2)");
    AddUnused(out, r.Unused({"INPUT_TRANSFER", "OUTPUT_TRANSFER", "HDR_BOOST", "GAME_BRIGHTNESS_NITS", "TONEMAP_PEAK_NITS",
                             "TONEMAP_ENABLED", "GAMMA_CORRECTION", "HDR_BOOST_APL_LIMITER"}));
}

bool Listed(const std::vector<std::string>& techniques, std::string_view name) {
    for (const auto& t : techniques)
        if (t == name || (t.size() > name.size() && t.compare(0, name.size(), name) == 0 && t[name.size()] == '@')) return true;
    return false;
}

// Where in Techniques= an effect is listed (its order), or -1.
int ListedAt(const std::vector<std::string>& techniques, std::string_view name) {
    for (size_t i = 0; i < techniques.size(); ++i)
        if (Listed({techniques[i]}, name)) return static_cast<int>(i);
    return -1;
}

const Values* SectionFor(const Parsed& p, std::string_view part) {
    for (const auto& [name, values] : p.sections)
        if (name.find(part) != std::string::npos) return &values;
    return nullptr;
}

}  // namespace

PresetImport ImportReShadePreset(std::string_view text) {
    PresetImport out;
    const Parsed p = Parse(text);
    static const Values kNone;
    const Values* pumbo = SectionFor(p, "advancedautohdr");
    const Values* renofx = SectionFor(p, "renofxhdrtoolkit");
    const int pumboAt = ListedAt(p.techniques, "advancedautohdr");
    const int renofxAt = ListedAt(p.techniques, "renofx");
    const bool hasPumbo = pumbo || pumboAt >= 0;
    const bool hasRenofx = renofx || renofxAt >= 0;
    if (!hasPumbo && !hasRenofx) {
        out.note = L"This preset has neither AdvancedAutoHDR nor the RenoFX HDR Toolkit, so there was nothing to import.";
        return out;
    }
    // Both: the one that is on, else the first listed, else AdvancedAutoHDR.
    bool usePumbo = hasPumbo;
    if (hasPumbo && hasRenofx) {
        if ((pumboAt >= 0) != (renofxAt >= 0)) usePumbo = pumboAt >= 0;
        else if (pumboAt >= 0) usePumbo = pumboAt < renofxAt;
    }
    if (usePumbo) {
        out.effect = PresetEffect::AdvancedAutoHdr;
        out.effectOn = pumboAt >= 0;
        ImportPumbo(Reader(pumbo ? *pumbo : kNone, kPumbo), out);
    } else {
        out.effect = PresetEffect::RenoFx;
        out.effectOn = renofxAt >= 0;
        ImportRenoFx(Reader(renofx ? *renofx : kNone, kRenoFx), out);
    }
    if (hasPumbo && hasRenofx) {
        const std::wstring other = usePumbo ? PresetEffectName(PresetEffect::RenoFx) : PresetEffectName(PresetEffect::AdvancedAutoHdr);
        out.note += std::wstring(out.note.empty() ? L"" : L" ") + L"The preset also has " + other + L", which was not imported.";
    }
    if (out.changes && !out.effectOn)
        out.note += std::wstring(out.note.empty() ? L"" : L" ") + L"The effect is off in this preset; its saved settings were used.";
    return out;
}

void ApplyPresetImport(const PresetImport& import, GameRule& rule) {
    if (!import.changes) return;
    if (import.hdrGame) {
        rule.hdrFix = import.hdrFix;
        rule.hdrBlackFloor = import.hdrBlackFloor;
        rule.hdrTonemap = import.hdrTonemap;
        if (import.hdrTonemap) rule.hdrPeakNits = import.hdrPeakNits;
        if (import.hdrGamePeakNits > 0) rule.hdrGamePeakNits = import.hdrGamePeakNits;
        rule.hdrBrightness = import.hdrBrightness;
        return;
    }
    rule.sdrHdr = import.sdrHdr;
    rule.sdrHdrPeakNits = import.sdrHdrPeakNits;
    rule.sdrHdrSrgb = import.sdrHdrSrgb;
    rule.sdrHdrHighlights = import.sdrHdrHighlights;
    if (import.setLimit) rule.sdrHdrLimit = import.sdrHdrLimit;
}

const wchar_t* PresetEffectName(PresetEffect effect) {
    switch (effect) {
    case PresetEffect::AdvancedAutoHdr: return L"AdvancedAutoHDR";
    case PresetEffect::RenoFx: return L"RenoFX HDR Toolkit";
    default: return L"";
    }
}

}  // namespace spikebuster::core
