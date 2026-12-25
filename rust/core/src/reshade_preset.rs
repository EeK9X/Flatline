//! ReShade preset import for the HDR tab. It reads a preset (.ini) and copies the settings of two Auto HDR effects:
//! AdvancedAutoHDR (PumboAutoHDR, MIT) and the RenoFX HDR Toolkit (MIT).
//!
//! An effect set up for an SDR game becomes "Make this game HDR", one for a game with its own HDR becomes "Fix this
//! game's HDR". Settings that Flatline has no match for are listed. The file is only read: nothing of ReShade runs.

use crate::rules::{Highlights, Rule};
use crate::sdr_hdr::MIN_PEAK_NITS;
use crate::text::{file_name, lower};
use std::collections::BTreeMap;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Effect {
    AdvancedAutoHdr,
    RenoFx,
}

impl Effect {
    pub const fn name(self) -> &'static str {
        match self {
            Effect::AdvancedAutoHdr => "AdvancedAutoHDR",
            Effect::RenoFx => "RenoFX HDR Toolkit",
        }
    }
}

/// What a preset changes in a game's rule.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Change {
    /// For a game with its own HDR. `peak` and `game_peak` are None where the preset has none.
    Hdr { fix: bool, black_floor: bool, tonemap: bool, peak: Option<i32>, brightness: i32, game_peak: Option<i32> },
    /// For an SDR game. `limit` is None where the effect has no bright-scene limiter of its own.
    Sdr { peak: i32, srgb: bool, highlights: Highlights, limit: Option<bool> },
}

impl Change {
    /// Leaves the rule's other HDR section alone.
    pub fn apply(self, rule: &mut Rule) {
        match self {
            Change::Hdr { fix, black_floor, tonemap, peak, brightness, game_peak } => {
                rule.hdr_fix = fix;
                rule.hdr_black_floor = black_floor;
                rule.hdr_tonemap = tonemap;
                rule.hdr_peak = peak.unwrap_or(rule.hdr_peak);
                rule.hdr_brightness = brightness;
                rule.hdr_game_peak = game_peak.unwrap_or(rule.hdr_game_peak);
            }
            Change::Sdr { peak, srgb, highlights, limit } => {
                rule.sdr_hdr = true;
                rule.sdr_hdr_peak = peak;
                rule.sdr_hdr_srgb = srgb;
                rule.sdr_hdr_highlights = highlights;
                rule.sdr_hdr_limit = limit.unwrap_or(rule.sdr_hdr_limit);
            }
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Import {
    /// None: the preset has neither.
    pub effect: Option<Effect>,
    /// On in ReShade.
    pub effect_on: bool,
    /// None: nothing to apply; `note` says why.
    pub change: Option<Change>,
    /// "Brightest highlights: 600 nits".
    pub applied: Vec<String>,
    /// Settings with no match in Flatline.
    pub skipped: Vec<&'static str>,
    /// Why nothing was imported, or a remark; may be empty.
    pub note: String,
}

/// Reads a preset file, UTF-8 or ANSI: the names it needs are plain ASCII.
pub fn import(file: &[u8]) -> Import {
    let text = String::from_utf8_lossy(file);
    let preset = Preset::parse(&text);
    let mut out = Import::default();
    let (pumbo, pumbo_at) = (preset.section("advancedautohdr"), preset.listed_at("advancedautohdr"));
    let (renofx, renofx_at) = (preset.section("renofxhdrtoolkit"), preset.listed_at("renofx"));
    let has_pumbo = pumbo.is_some() || pumbo_at.is_some();
    let has_renofx = renofx.is_some() || renofx_at.is_some();
    // Of both: the one that is on, else the first listed, else AdvancedAutoHDR.
    let effect = match (pumbo_at, renofx_at) {
        _ if !has_pumbo && !has_renofx => {
            out.note = "This preset has neither AdvancedAutoHDR nor the RenoFX HDR Toolkit, so there was nothing to \
                        import."
                .into();
            return out;
        }
        _ if !has_pumbo => Effect::RenoFx,
        _ if !has_renofx => Effect::AdvancedAutoHdr,
        (None, Some(_)) => Effect::RenoFx,
        (Some(pumbo), Some(renofx)) if renofx < pumbo => Effect::RenoFx,
        _ => Effect::AdvancedAutoHdr,
    };
    out.effect = Some(effect);
    let other = match effect {
        Effect::AdvancedAutoHdr => {
            out.effect_on = pumbo_at.is_some();
            import_pumbo(&Reader { values: pumbo, known: &PUMBO }, &mut out);
            Effect::RenoFx
        }
        Effect::RenoFx => {
            out.effect_on = renofx_at.is_some();
            import_renofx(&Reader { values: renofx, known: &RENOFX }, &mut out);
            Effect::AdvancedAutoHdr
        }
    };
    if has_pumbo && has_renofx {
        out.remark(&format!("The preset also has {}, which was not imported.", other.name()));
    }
    if out.change.is_some() && !out.effect_on {
        out.remark("The effect is off in this preset; its saved settings were used.");
    }
    out
}

/// A section's values by name.
type Values<'a> = BTreeMap<&'a str, &'a str>;

#[derive(Default)]
struct Preset<'a> {
    /// The effects that are on: "name@file.fx" or "name", in lower case.
    techniques: Vec<String>,
    /// By the effect's file name, in lower case.
    sections: BTreeMap<String, Values<'a>>,
}

impl<'a> Preset<'a> {
    fn parse(text: &'a str) -> Self {
        let mut preset = Self::default();
        let mut section = String::new(); // Empty: ReShade's own lines, before the first effect.
        let text = text.strip_prefix('\u{FEFF}').unwrap_or(text);
        for line in text.split(['\r', '\n']).map(str::trim).filter(|line| !line.starts_with([';', '#'])) {
            if let Some(name) = line.strip_prefix('[') {
                // May carry a folder.
                section = lower(file_name(name.split(']').next().unwrap_or(name).trim()));
            } else if let Some((key, value)) = line.split_once('=') {
                let (key, value) = (key.trim_end(), value.trim_start());
                if !section.is_empty() {
                    preset.sections.entry(section.clone()).or_default().insert(key, value);
                } else if key.eq_ignore_ascii_case("techniques") {
                    preset.techniques.extend(value.split(',').map(|item| lower(item.trim())));
                }
            }
        }
        preset
    }

    fn section(&self, part: &str) -> Option<&Values<'a>> {
        self.sections.iter().find(|(name, _)| name.contains(part)).map(|(_, values)| values)
    }

    fn listed_at(&self, name: &str) -> Option<usize> {
        self.techniques.iter().position(|item| item.split('@').next() == Some(name))
    }
}

/// An effect's settings: the name in the preset, the default and the label.
type Known = (&'static str, f64, &'static str);

/// Every user setting of AdvancedAutoHDR.fx.
const PUMBO: [Known; 21] = [
    ("IN_COLOR_SPACE", 2.0, "Input color space"),
    ("OUTPUT_WHITE_LEVEL_NITS", 80.0, "Output paper white"),
    ("OUT_OF_GAMUT_COLORS_BEHAVIOUR", 0.0, "Out of gamut colors"),
    ("OUT_COLOR_SPACE", 0.0, "Output color space"),
    ("FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE", 0.0, "Fix sRGB / gamma 2.2 mismatch"),
    ("SOURCE_HDR_WHITE_LEVEL_NITS", 80.0, "Source HDR paper white"),
    ("HDR_TONEMAP", 0.0, "HDR tonemap"),
    ("HDR_SOURCE_PEAK_WHITE", 0.0, "Source peak brightness"),
    ("HDR_PEAK_WHITE", 750.0, "HDR display peak brightness"),
    ("HDR_HIGHLIGHTS_SHOULDER_START_ALPHA", 0.5, "Tonemap shoulder start"),
    ("AUTO_HDR_METHOD", 0.0, "Auto HDR method"),
    ("AUTO_HDR_SHOULDER_START_ALPHA", 0.0, "Auto HDR shoulder start"),
    ("AUTO_HDR_MAX_NITS", 400.0, "Auto HDR target brightness"),
    ("AUTO_HDR_SHOULDER_POW", 2.5, "Auto HDR shoulder pow"),
    ("INVERSE_TONEMAP_METHOD", 0.0, "Inverse tone mapping"),
    ("TONEMAPPER_WHITE_LEVEL", 2.0, "Inverse tonemapper white level"),
    ("INVERSE_TONEMAP_COLOR_CONSERVATION", 0.0, "Inverse tonemap color conservation"),
    ("BLACK_FLOOR_LUMINANCE", 0.0, "Black floor"),
    ("SHADOW_TUNING", 1.0, "Shadow"),
    ("HIGHLIGHT_SATURATION", 1.0, "Highlight saturation"),
    ("EXTRA_HDR_SATURATION", 0.0, "Extra HDR saturation"),
];

/// Every user setting of RenoFXHDRToolkit.fx.
const RENOFX: [Known; 41] = [
    ("INPUT_TRANSFER", 0.0, "Input Transfer"),
    ("INPUT_SCALING_NITS", 100.0, "Input Scaling"),
    ("MAX_INPUT_WHITE_NITS", 100.0, "Input Peak Nits"),
    ("OUTPUT_TRANSFER", 0.0, "Output Transfer"),
    ("GAME_BRIGHTNESS_NITS", 100.0, "Game Brightness"),
    ("TONEMAP_PEAK_NITS", 1000.0, "Output Peak Nits"),
    ("GAMMA_CORRECTION", 1.0, "SDR EOTF Emulation"),
    ("SHOW_PEAK_BRIGHTNESS", 0.0, "Show Estimated Peak"),
    ("SEPARATE_SCENE_UI_SCALING", 0.0, "RenoDX Pipeline Insert"),
    ("UI_BRIGHTNESS_NITS", 100.0, "UI Brightness"),
    ("PIPELINE_DEBUG_VIEW", 0.0, "Pipeline Debug View"),
    ("HDR_BOOST", 1.0, "HDR Boost"),
    ("HDR_BOOST_START", 0.15, "HDR Boost Start"),
    ("HDR_BOOST_RAMP_INTENSITY", 1.0, "Ramp Intensity"),
    ("HDR_BOOST_GAMUT_EXPANSION", 50.0, "Gamut Expansion"),
    ("HDR_BOOST_APL_LIMITER", 1.0, "APL Limiter"),
    ("HANS_MODE", 0.0, "Highlight Analysis"),
    ("HANS_SIZE", 24.0, "Highlight Size"),
    ("HANS_LOCAL_CONTRAST_THRESHOLD", 0.25, "Local Contrast Threshold"),
    ("HANS_STRENGTH", 100.0, "Analysis Strength"),
    ("HANS_FLOOR", 20.0, "Non-Highlight Boost"),
    ("HANS_RESPONSE_GAMMA", 1.0, "Map Response"),
    ("HANS_DEBUG_VIEW", 0.0, "Highlight Analysis Debug View"),
    ("HIGHLIGHTS", 50.0, "Highlights"),
    ("HIGHLIGHT_CONTRAST", 50.0, "Highlight Contrast"),
    ("CONTRAST", 50.0, "Contrast"),
    ("SHADOW_CONTRAST", 50.0, "Shadow Contrast"),
    ("SHADOWS", 50.0, "Shadows"),
    ("FLARE", 0.0, "Flare"),
    ("SATURATION", 50.0, "Saturation"),
    ("HIGHLIGHT_SATURATION", 50.0, "Highlight Saturation"),
    ("BLOWOUT", 0.0, "Blowout"),
    ("COLOR_TEMPERATURE_KELVIN", 6500.0, "White Point"),
    ("GRADING_MID_GRAY", 0.18, "Mid Gray"),
    ("TONEMAP_ENABLED", 2.0, "Tone Mapper"),
    ("GAMUT_COMPRESSION_ENABLED", 1.0, "Gamut Compression"),
    ("HDR_BOOST_SPACE", 3.0, "Inverse Tone Mapping Working Space"),
    ("GRADING_SPACE", 3.0, "Grading Working Space"),
    ("TONEMAP_SPACE", 3.0, "Tone Map Working Space"),
    ("GAMMA_CORRECTION_WORKING_SPACE", 0.0, "Gamma Correction Working Space"),
    ("SATURATION_SPACE", 0.0, "Saturation Space"),
];

/// An effect's values, with the defaults for those the preset doesn't have.
struct Reader<'a> {
    values: Option<&'a Values<'a>>,
    known: &'static [Known],
}

impl Reader<'_> {
    fn set(&self, key: &str) -> Option<f64> {
        leading_number(self.values?.get(key)?)
    }

    fn get(&self, key: &str) -> f64 {
        let default = || self.known.iter().find(|(name, ..)| *name == key).map_or(0.0, |(_, default, _)| *default);
        self.set(key).unwrap_or_else(default)
    }

    /// For choices.
    fn int(&self, key: &str) -> i32 {
        self.get(key).round() as i32
    }

    /// The settings away from their default that Flatline didn't use.
    fn unused(&self, used: &[&str]) -> impl Iterator<Item = &'static str> {
        self.known.iter().filter_map(move |(key, default, label)| {
            let changed = |value: f64| (value - default).abs() > 1e-6 * default.abs().max(1.0);
            (!used.contains(key) && self.set(key).is_some_and(changed)).then_some(*label)
        })
    }
}

/// The number a value starts with: a vector is a list with commas, and only its first number counts.
fn leading_number(value: &str) -> Option<f64> {
    const LONGEST: usize = 64;
    let end = value.bytes().take(LONGEST).take_while(|c| c.is_ascii_digit() || b"+-.eE".contains(c)).count();
    (1..=end).rev().find_map(|end| value[..end].parse().ok()).filter(|number: &f64| number.is_finite())
}

fn clamp_nits(nits: f64) -> i32 {
    nits.clamp(f64::from(MIN_PEAK_NITS), 10_000.0).round() as i32
}

const fn on_off(on: bool) -> &'static str {
    if on { "on" } else { "off" }
}

impl Import {
    fn remark(&mut self, text: &str) {
        if !self.note.is_empty() {
            self.note.push(' ');
        }
        self.note.push_str(text);
    }

    /// The effect is set up for a game with its own HDR. `game_peak`: 0 where the preset has none.
    fn set_hdr(&mut self, black_floor: bool, tonemap: bool, peak: f64, brightness: f64, game_peak: f64) {
        let peak = tonemap.then(|| clamp_nits(peak));
        let game_peak = (tonemap && game_peak >= 100.0).then(|| game_peak.min(10_000.0).round() as i32);
        let nearest = (brightness.clamp(50.0, 200.0) / 5.0).round() as i32 * 5;
        let fix = black_floor || tonemap || nearest != 100;
        self.change = Some(Change::Hdr { fix, black_floor, tonemap, peak, brightness: nearest, game_peak });
        self.applied = vec![
            format!("Fix this game's HDR: {}", on_off(fix)),
            format!("Deeper blacks (gamma 2.2): {}", on_off(black_floor)),
            match peak {
                Some(peak) => format!("Fit highlights to the display: on, brightest highlights {peak} nits"),
                None => "Fit highlights to the display: off".into(),
            },
            format!("Overall brightness: {nearest}%"),
        ];
        self.applied.extend(game_peak.map(|peak| format!("Game's peak brightness: {peak} nits")));
        if (brightness - f64::from(nearest)).abs() > 2.5 {
            self.note = "Its brightness is outside Flatline's 50% to 200%, so the nearest value was used.".into();
        }
    }

    /// The effect turns an SDR game into HDR.
    fn set_sdr(&mut self, peak: f64, srgb: bool, highlights: Highlights, limit: Option<bool>) {
        let peak = clamp_nits(peak);
        self.change = Some(Change::Sdr { peak, srgb, highlights, limit });
        self.applied = vec![
            "Make this game HDR: on".into(),
            format!("Brightest highlights: {peak} nits"),
            format!("Lighter shadows (sRGB curve): {}", on_off(srgb)),
        ];
    }
}

fn import_pumbo(r: &Reader, out: &mut Import) {
    let input = r.int("IN_COLOR_SPACE");
    if matches!(input, 4 | 5) {
        // scRGB or HDR10: the game has its own HDR.
        out.set_hdr(
            r.int("FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE") != 0,
            r.int("HDR_TONEMAP") != 0,
            r.get("HDR_PEAK_WHITE"),
            100.0 * r.get("OUTPUT_WHITE_LEVEL_NITS") / r.get("SOURCE_HDR_WHITE_LEVEL_NITS").max(1.0),
            r.get("HDR_SOURCE_PEAK_WHITE"),
        );
        out.skipped.extend(r.unused(&[
            "IN_COLOR_SPACE",
            "OUT_COLOR_SPACE",
            "FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE",
            "HDR_TONEMAP",
            "HDR_PEAK_WHITE",
            "OUTPUT_WHITE_LEVEL_NITS",
            "SOURCE_HDR_WHITE_LEVEL_NITS",
            "HDR_SOURCE_PEAK_WHITE",
        ]));
        return;
    }
    let method = r.int("AUTO_HDR_METHOD");
    if method == 0 || r.get("AUTO_HDR_SHOULDER_START_ALPHA") >= 1.0 {
        out.note = if r.int("INVERSE_TONEMAP_METHOD") != 0 {
            "This preset makes HDR with inverse tone mapping only, which Flatline doesn't have. Nothing was changed."
        } else {
            "Auto HDR is set to None in this preset, so it doesn't make the game HDR. Nothing was changed."
        }
        .into();
        return;
    }
    // By the brightest channel, alone or with the luminance, is what Bright colors does.
    let (highlights, label) = if matches!(method, 5 | 6) {
        (Highlights::BrightColors, "Highlights: Brighter highlights and colors")
    } else {
        (Highlights::Normal, "Highlights: Brighter highlights")
    };
    // Auto (SDR) and sRGB decode with the sRGB curve; gamma 2.4 has no match.
    out.set_sdr(r.get("AUTO_HDR_MAX_NITS"), matches!(input, 0 | 1), highlights, None);
    out.applied.push(label.into());
    if input == 3 {
        out.skipped.push("Input color space gamma 2.4 (Flatline uses gamma 2.2)");
    }
    out.skipped.extend(r.unused(&["IN_COLOR_SPACE", "OUT_COLOR_SPACE", "AUTO_HDR_METHOD", "AUTO_HDR_MAX_NITS"]));
}

fn import_renofx(r: &Reader, out: &mut Import) {
    let input = r.int("INPUT_TRANSFER");
    let boost = r.get("HDR_BOOST");
    let boosts = boost > 1.0 + 1e-6;
    // Auto follows the picture ReShade saw: a boost above 1x is for an SDR game.
    if matches!(input, 5 | 6) || (input == 0 && !boosts) {
        out.set_hdr(
            r.int("GAMMA_CORRECTION") != 0,
            r.int("TONEMAP_ENABLED") != 0,
            r.get("TONEMAP_PEAK_NITS"),
            100.0 * r.get("GAME_BRIGHTNESS_NITS") / r.get("INPUT_SCALING_NITS").max(1.0),
            0.0,
        );
        out.skipped.extend(r.unused(&[
            "INPUT_TRANSFER",
            "OUTPUT_TRANSFER",
            "GAMMA_CORRECTION",
            "TONEMAP_ENABLED",
            "TONEMAP_PEAK_NITS",
            "GAME_BRIGHTNESS_NITS",
            "INPUT_SCALING_NITS",
        ]));
        return;
    }
    if !boosts {
        out.note = "HDR Boost is 1x in this preset, so it doesn't make the game HDR. Nothing was changed.".into();
        return;
    }
    // The boost is how far above the game's white its brightest parts go.
    let mut peak = boost * r.get("GAME_BRIGHTNESS_NITS");
    if r.int("TONEMAP_ENABLED") != 0 {
        peak = peak.min(r.get("TONEMAP_PEAK_NITS"));
    }
    // SDR EOTF Emulation (gamma 2.2) replaces the sRGB curve.
    let srgb = matches!(input, 0 | 2) && r.int("GAMMA_CORRECTION") == 0;
    let limit = r.int("HDR_BOOST_APL_LIMITER") != 0;
    out.set_sdr(peak, srgb, Highlights::Normal, Some(limit));
    out.applied.push(format!("Limit bright scenes: {}", on_off(limit)));
    match input {
        1 => out.skipped.push("Input Transfer Linear (Flatline uses gamma 2.2)"),
        4 => out.skipped.push("Input Transfer BT.1886 (Flatline uses gamma 2.2)"),
        _ => {}
    }
    out.skipped.extend(r.unused(&[
        "INPUT_TRANSFER",
        "OUTPUT_TRANSFER",
        "HDR_BOOST",
        "GAME_BRIGHTNESS_NITS",
        "TONEMAP_PEAK_NITS",
        "TONEMAP_ENABLED",
        "GAMMA_CORRECTION",
        "HDR_BOOST_APL_LIMITER",
    ]));
}
