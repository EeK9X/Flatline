//! The HDR tab: what the display and the game do, and the lists of HDR mods.

use crate::text::{file_name, lower};
use std::cmp::Reverse;
use std::collections::BTreeSet;
use std::fmt::Write as _;

/// What the game sends to the display, by its number in the limiter DLL's shared block (0: no frame seen yet).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum Signal {
    Sdr = 1,
    /// 16-bit float, linear.
    Scrgb = 2,
    /// 10-bit PQ.
    Hdr10 = 3,
}

/// Who made the HDR picture, by its number in the same block.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(i32)]
pub enum MadeBy {
    /// Or a mod in it.
    #[default]
    Game = 0,
    /// "Make this game HDR".
    Flatline = 1,
    Phosphor = 2,
}

/// An HDR tool inside the game.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Tool {
    RenoDx,
    Luma,
    AutoHdrAddon,
    SpecialK,
}

impl Tool {
    /// By a loaded file's lower case name.
    pub fn from_module(file: &str) -> Option<Self> {
        if matches!(file, "specialk64.dll" | "specialk32.dll") {
            return Some(Tool::SpecialK);
        }
        let addons = [("renodx", Tool::RenoDx), ("luma", Tool::Luma), ("autohdr", Tool::AutoHdrAddon)];
        addons.into_iter().find(|(start, _)| is_reshade_addon(file) && file.starts_with(start)).map(|(_, tool)| tool)
    }

    /// As part of a sentence.
    const fn name(self) -> &'static str {
        match self {
            Tool::RenoDx => "RenoDX",
            Tool::Luma => "Luma",
            Tool::AutoHdrAddon => "the AutoHDR add-on",
            Tool::SpecialK => "Special K",
        }
    }
}

/// By a file's lower case name. One that loads is worth reading the game's module list again for.
pub fn is_reshade_addon(file: &str) -> bool {
    [".addon64", ".addon32", ".addon"].iter().any(|end| file.ends_with(end))
}

/// The number after "key=" in "a=1;key=2097;b=0": whether it is odd, and whether it isn't 0.
fn setting(text: &str, key: &str) -> Option<(bool, bool)> {
    text.split([';', ' ']).find_map(|item| {
        let value = item.strip_prefix(key)?.strip_prefix('=')?.as_bytes();
        let digits = &value[..value.iter().take_while(|c| c.is_ascii_digit()).count()];
        Some((digits.last()? % 2 == 1, digits.iter().any(|c| *c != b'0')))
    })
}

/// Windows Auto HDR for all games, from the DirectXUserGlobalSettings text: the value's lowest bit.
pub fn auto_hdr_on(global_settings: &str) -> bool {
    setting(global_settings, "AutoHDREnable").is_some_and(|(odd, _)| odd)
}

/// Windows Auto HDR forced on for one game, from its D3DBehaviors text.
pub fn auto_hdr_forced(behaviors: &str) -> bool {
    setting(behaviors, "BufferUpgradeOverride").is_some_and(|(_, set)| set)
}

/// The display the game is on. 0 nits: unknown.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Display {
    /// Windows HDR is on for it.
    pub hdr_on: bool,
    /// From Windows: the calibration when there is one, else the display's own data.
    pub peak_nits: i32,
    pub full_frame_nits: i32,
    /// Windows' "SDR content brightness".
    pub sdr_white_nits: i32,
    /// Has a Windows HDR Calibration profile; None: can't tell (Windows 10).
    pub calibrated: Option<bool>,
}

/// The game being measured.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Game {
    pub name: String,
    pub signal: Option<Signal>,
    /// The game chose its color mode before Flatline joined, so its 10-bit output is only taken to be HDR10.
    pub guessed: bool,
    pub made_by: MadeBy,
    pub tools: BTreeSet<Tool>,
    pub reshade: bool,
    /// On in the NVIDIA driver.
    pub rtx_hdr: bool,
    /// Windows Auto HDR is on, for all games or this one.
    pub auto_hdr: bool,
}

/// None: no display read yet.
pub fn display_summary(display: Option<&Display>) -> String {
    let Some(d) = display else { return "Not read yet.".into() };
    if !d.hdr_on {
        return "Windows HDR is off.".into();
    }
    let mut out = String::from("HDR on");
    let values = [
        ("Peak brightness", d.peak_nits),
        ("Full-screen brightness", d.full_frame_nits),
        ("SDR content brightness", d.sdr_white_nits),
    ];
    for (name, nits) in values {
        if nits > 0 {
            let _ = write!(out, "\n{name}: {nits} nits");
        }
    }
    out.push_str(match d.calibrated {
        Some(true) => "\nCalibrated: yes",
        Some(false) => "\nCalibrated: no",
        None => "",
    });
    out
}

/// None: no game is running.
pub fn game_summary(game: Option<&Game>) -> String {
    let Some(g) = game else { return "No game running.".into() };
    let output = match (g.signal, g.made_by) {
        (Some(Signal::Sdr), _) => "SDR",
        (Some(Signal::Scrgb), MadeBy::Flatline) => "HDR, made by Flatline (Make this game HDR)",
        (Some(Signal::Scrgb), MadeBy::Phosphor) => "HDR, made by Phosphor",
        (Some(Signal::Scrgb), MadeBy::Game) => "HDR",
        (Some(Signal::Hdr10), _) if g.guessed => "HDR10 (probably)",
        (Some(Signal::Hdr10), _) => "HDR10",
        (None, _) => "shows once Flatline's limiter runs in the game",
    };
    let mut on: Vec<&str> = g.tools.iter().map(|tool| tool.name().trim_start_matches("the ")).collect();
    // Every tool but Special K is a ReShade add-on itself.
    if g.reshade && g.tools.iter().all(|tool| *tool == Tool::SpecialK) {
        on.push("ReShade");
    }
    if g.rtx_hdr {
        on.push("RTX HDR");
    }
    if g.auto_hdr {
        on.push("Windows Auto HDR");
    }
    let name = if g.name.is_empty() { "Game" } else { &g.name };
    let tools = if on.is_empty() { "" } else { "\nHDR tools: " };
    format!("{name}\nOutput: {output}{tools}{}", on.join(", "))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NoteKind {
    Warning,
    /// About the game.
    Game,
    /// About the display.
    Display,
}

#[derive(Clone, Debug)]
pub struct Note {
    pub kind: NoteKind,
    pub text: String,
}

/// The notes under the HDR status, warnings first.
pub fn notes(display: Option<&Display>, game: Option<&Game>) -> Vec<Note> {
    let mut out = Vec::new();
    let mut add = |kind, text: String| out.push(Note { kind, text });
    let hdr_on = display.map(|d| d.hdr_on);
    if let Some(g) = game {
        let tool = g.tools.first().map(|tool| tool.name());
        let what = match (g.rtx_hdr, g.auto_hdr) {
            (true, true) => "RTX HDR and Windows Auto HDR are both on",
            (true, false) => "RTX HDR is on for this game",
            (false, true) => "Windows Auto HDR is on",
            (false, false) => "",
        };
        if let Some(tool) = tool {
            let fix = match (g.rtx_hdr, g.auto_hdr) {
                (true, true) => " makes this game HDR. Turn both off for this game",
                (true, false) => " makes it HDR. Turn RTX HDR off for this game (NVIDIA app)",
                _ => " makes this game HDR. Turn Auto HDR off for this game",
            };
            if !what.is_empty() {
                let text = format!("{what} while {tool}{fix}, or the picture can look washed out.");
                add(NoteKind::Warning, text);
            }
            if hdr_on == Some(false) {
                add(NoteKind::Warning, format!("Windows HDR is off for this display, so {tool} can't show HDR."));
            }
        } else if g.rtx_hdr && g.auto_hdr && matches!(g.signal, None | Some(Signal::Sdr)) {
            add(NoteKind::Warning, format!("{what} for this game. Keep one of them."));
        }
        if g.signal == Some(Signal::Sdr) && hdr_on == Some(true) && tool.is_none() {
            let text = match outside_hdr(g) {
                Some(outside) => format!(
                    "{outside} turns this SDR game into HDR after the game has drawn it, where no app can change it, \
                     so Flatline's fixes can't reach it. For deeper blacks and highlights fitted to your display, turn \
                     it off for this game and use Make this game HDR below."
                ),
                None => "The game sends SDR, so Windows shows it at SDR brightness and there's no HDR to fix. Make \
                         this game HDR (below) turns it into HDR."
                    .into(),
            };
            add(NoteKind::Game, text);
        }
        if g.guessed {
            let text = "The game chose its color mode before Flatline joined, so its 10-bit output is taken to be \
                        HDR10. Restart the game with Flatline running to be sure.";
            add(NoteKind::Game, text.into());
        }
    }
    if display.is_some_and(|d| d.hdr_on && d.calibrated == Some(false)) {
        let text = "This display has no HDR calibration, so its brightness values come from the display itself and are \
                    often wrong on TVs. Run the free Windows HDR Calibration app once (with the TV in the game mode \
                    you play in, HGIG where offered).";
        add(NoteKind::Display, text.into());
    }
    out
}

/// What turns the game's SDR into HDR after the game has drawn it.
fn outside_hdr(game: &Game) -> Option<&'static str> {
    if game.auto_hdr { Some("Windows Auto HDR") } else { game.rtx_hdr.then_some("RTX HDR") }
}

/// What "Fix this game's HDR" says when the game has no HDR of its own to fix.
pub fn fix_idle_text(game: &Game) -> String {
    match (game.made_by, outside_hdr(game)) {
        (MadeBy::Flatline, _) => "Not needed: Make this game HDR (below) makes this game's HDR with gamma 2.2 blacks \
             and highlights fitted to your display. Set its brightest highlights there."
            .into(),
        (MadeBy::Phosphor, _) => "Not needed: Phosphor's HDR switch makes this game's HDR, already fitted to your \
             display, so Flatline leaves it alone."
            .into(),
        (MadeBy::Game, Some(outside)) => format!(
            "The game sends SDR, and {outside} turns it into HDR after the game, where no app can fix it. For the \
             fixes, turn it off for this game and use Make this game HDR below."
        ),
        (MadeBy::Game, None) => "Waiting for HDR: the game sends SDR. If it has an HDR setting, turn that on. If not, \
             use Make this game HDR below."
            .into(),
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Source {
    RenoDx,
    Luma,
}

/// A mod from a list on the web. Its texts and link come from there: show them as plain text, and open the link only
/// after `is_allowed_link`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Mod {
    pub source: Source,
    pub name: String,
    /// The list's section: "Unity Engine"; empty for mods of one game.
    pub group: String,
    /// The mod's page, or else the list's; never a file.
    pub link: String,
    pub in_progress: bool,
    /// The list's note when it warns of online bans or anti-cheat, else empty.
    pub warning: String,
}

/// Whether Flatline may open a link from a mod list: https on GitHub or Nexus Mods, no user name or port.
pub fn is_allowed_link(url: &str) -> bool {
    let Some(rest) = url.strip_prefix("https://") else { return false };
    let host = lower(rest.split(['/', '?', '#']).next().unwrap_or_default());
    let known = ["github.com", "raw.githubusercontent.com", "nexusmods.com", "www.nexusmods.com"];
    let page = |owner: &str| owner.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'-') && !owner.is_empty();
    url.len() <= 2048
        && !url.contains(|c: char| c <= ' ' || matches!(c, '\x7f' | '\\' | '"' | '<' | '>'))
        && (known.contains(&host.as_str()) || host.strip_suffix(".github.io").is_some_and(page))
}

/// A file (a zip, an add-on, a release's download), not a page.
pub fn is_download_link(url: &str) -> bool {
    let path = lower(url.split(['?', '#']).next().unwrap_or_default());
    let ends = [".zip", ".7z", ".rar", ".addon64", ".addon32", ".addon", ".exe", ".dll", ".msi"];
    path.contains("/releases/download/")
        || path.contains("/releases/latest/download/")
        || ends.iter().any(|end| path.ends_with(end))
}

/// The first link in a line of Markdown that is a page Flatline may open. Badge images don't count.
fn page_link(mut line: &str) -> Option<&str> {
    loop {
        line = &line[line.find("](https://")? + 2..];
        let (url, rest) = line.split_at(line.find([')', ' ']).unwrap_or(line.len()));
        if !url.contains("img.shields.io") && is_allowed_link(url) && !is_download_link(url) {
            return Some(url);
        }
        line = rest;
    }
}

/// Without images, link targets, tags and emphasis: "[![x](img)](url) Name [a](b)" -> "Name a".
fn plain_text(cell: &str) -> String {
    let mut out = String::new();
    let mut rest = cell;
    let mut previous = b' ';
    while let Some(c) = rest.chars().next() {
        // Up to where to skip.
        let end = match c {
            '!' if rest.starts_with("![") => {
                rest.find("](").and_then(|close| rest[close..].find(')').map(|end| close + end))
            }
            '(' if previous == b']' => rest.find(')'),
            '<' => {
                out.push(' ');
                rest.find('>')
            }
            '[' | ']' | '*' | '`' => Some(0),
            _ => {
                out.push(c);
                Some(c.len_utf8() - 1)
            }
        };
        let Some(end) = end else { break };
        previous = rest.as_bytes()[end];
        rest = &rest[end + 1..];
    }
    out.trim().into()
}

/// A note about online bans or anti-cheat: one printable line of at most 160 letters. Empty for any other.
fn warning_from(note: &str) -> String {
    let note_lower = lower(note);
    let ban = |word: &str| matches!(word, "ban" | "bans" | "banned" | "banning");
    if !note_lower.split(|c: char| !c.is_alphabetic()).any(ban)
        && !note_lower.contains("anti-cheat")
        && !note_lower.contains("anticheat")
    {
        return String::new();
    }
    // Characters that turn the writing direction around could make the text read as something else.
    let hidden = |c: char| c.is_control() || matches!(c, '\u{202A}'..='\u{202E}' | '\u{2066}'..='\u{2069}');
    let words: Vec<&str> = note.split(|c: char| c == ' ' || hidden(c)).filter(|word| !word.is_empty()).collect();
    let text = words.join(" ");
    match text.char_indices().nth(159) {
        Some((cut, last)) if cut + last.len_utf8() < text.len() => format!("{}…", &text[..cut]),
        _ => text,
    }
}

/// The columns of a table with mods.
struct Columns {
    name: usize,
    status: Option<usize>,
    notes: Option<usize>,
}

/// The mods in a wiki page's tables, without planned and deprecated ones. `page`: the link for a mod without one.
pub fn parse_mods(markdown: &str, source: Source, page: &str) -> Vec<Mod> {
    let mut mods = Vec::new();
    let (mut group, mut group_link) = (String::new(), page);
    let (mut skip, mut in_progress) = (false, false);
    let mut columns: Option<Columns> = None;
    for line in markdown.lines().map(str::trim).filter(|line| !line.is_empty()) {
        if line.starts_with("##") || line.starts_with("# ") {
            let heading = plain_text(line.trim_start_matches('#'));
            let name = lower(&heading);
            let has = |part: &str| name.contains(part);
            let progress = has("work in progress");
            let whole_list = matches!(name.as_str(), "list" | "legend" | "completed mods" | "wip mods");
            skip = has("deprecated") || has("planned") || has("installation");
            in_progress = has("wip") || progress;
            group = if whole_list || progress || name == "multi-game mods" { String::new() } else { heading };
            group_link = page_link(line).unwrap_or(page);
            columns = None;
            continue;
        }
        let Some(row) = line.strip_prefix('|') else {
            columns = None;
            continue;
        };
        let mut cells: Vec<&str> = row.split('|').map(str::trim).collect();
        cells.pop(); // What follows the last line.
        if !cells.is_empty() && cells.iter().all(|cell| cell.trim_matches([':', '-', ' ']).is_empty()) {
            continue;
        }
        let Some(Columns { name, status, notes }) = columns else {
            let titles: Vec<String> = cells.iter().map(|cell| lower(&plain_text(cell))).collect();
            columns = Some(Columns {
                name: titles.iter().rposition(|title| title == "name" || title == "game").unwrap_or(0),
                status: titles.iter().rposition(|title| title == "status"),
                notes: titles.iter().rposition(|title| title.contains("note")),
            });
            continue;
        };
        let cell = |column: Option<usize>| column.and_then(|at| cells.get(at)).copied();
        let name = cell(Some(name)).map(plain_text).unwrap_or_default();
        let status = cell(status).unwrap_or(line);
        let planned = status.contains('\u{1F4A1}') || status.contains(":bulb:");
        if skip || planned || mod_key(&name).is_empty() {
            continue;
        }
        mods.push(Mod {
            source,
            name,
            group: group.clone(),
            link: page_link(line).unwrap_or(group_link).into(),
            in_progress: in_progress || status.contains(":construction:") || status.contains('\u{1F6A7}'),
            warning: cell(notes).map(|note| warning_from(&plain_text(note))).unwrap_or_default(),
        });
    }
    mods
}

/// "The Final Fantasy VII Remake: Intergrade" -> "finalfantasyviiremakeintergrade".
pub fn mod_key(name: &str) -> String {
    let mut key: String = name.chars().filter(char::is_ascii_alphanumeric).map(|c| c.to_ascii_lowercase()).collect();
    if key.len() > 6 && key.starts_with("the") {
        key.drain(..3);
    }
    key
}

/// The mods for a game known by `names`: with the same key, or one key the start of the other. Best first, at most 6.
pub fn match_mods<'a, S: AsRef<str>>(mods: &'a [Mod], names: &[S]) -> Vec<&'a Mod> {
    // One short word ("Content", a Game Pass folder) is too common to stand for a longer name.
    let telling = |key: &str, name: &str| {
        let words = name.split(|c: char| !c.is_alphanumeric()).filter(|word| !word.is_empty());
        key.len() >= 10 || (key.len() >= 6 && words.count() >= 2)
    };
    let names: Vec<(String, &str)> = names.iter().map(|name| (mod_key(name.as_ref()), name.as_ref())).collect();
    let mut found: Vec<(bool, &Mod)> = Vec::new();
    for candidate in mods {
        let key = mod_key(&candidate.name);
        let exact = names.iter().any(|(name_key, _)| *name_key == key);
        let similar = names.iter().any(|(name_key, name)| {
            if key.len() < name_key.len() {
                telling(&key, &candidate.name) && name_key.starts_with(&key)
            } else {
                telling(name_key, name) && key.starts_with(name_key)
            }
        });
        if !key.is_empty() && (exact || similar) {
            found.push((exact, candidate));
        }
    }
    found.sort_by_key(|(exact, candidate)| Reverse((*exact, candidate.group.is_empty())));
    found.into_iter().take(6).map(|(_, candidate)| candidate).collect()
}

/// Names to look a game up by, from its exe's path: its folder in a games library, and the exe's own folder unless it
/// has a common name.
pub fn game_names_from_path(exe: &str) -> Vec<&str> {
    let mut folders: Vec<&str> = exe.split(['\\', '/']).collect();
    folders.pop();
    folders.retain(|folder| !folder.is_empty());
    let Some(own) = folders.last().copied() else { return Vec::new() };
    let in_library = |libraries: &[&str]| {
        folders.windows(2).find(|pair| libraries.iter().any(|library| pair[0].eq_ignore_ascii_case(library))).map(
            |pair| {
                // "Publisher.Game_1.0.0.0_x64__id".
                let store = pair[0].eq_ignore_ascii_case("windowsapps");
                if store { pair[1].split('_').next().unwrap_or_default() } else { pair[1] }
            },
        )
    };
    // A plain "Games" folder counts only when no store's own folder is in the path.
    let library = in_library(&["common", "gog games", "epic games", "xboxgames", "windowsapps"])
        .or_else(|| in_library(&["games"]));
    let generic = [
        "bin", "binaries", "win64", "win32", "x64", "x86", "game", "retail", "client", "shipping", "content", "build",
        "release", "app", "data",
    ];
    let own = (library != Some(own) && !generic.contains(&lower(own).as_str())).then_some(own);
    library.into_iter().chain(own).collect()
}

/// An engine with one mod for most of its games.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Engine {
    Unity,
    Unreal,
}

impl Engine {
    pub const fn name(self) -> &'static str {
        match self {
            Engine::Unity => "Unity",
            Engine::Unreal => "Unreal",
        }
    }

    /// From the game's exe and the names of what lies beside it, any case.
    pub fn detect<S: AsRef<str>>(exe: &str, beside: &[S]) -> Option<Self> {
        let exe = lower(file_name(exe));
        let stem = exe.rsplit_once('.').map_or(exe.as_str(), |(stem, _)| stem);
        let unity = |name: &str| {
            matches!(name, "unityplayer.dll" | "gameassembly.dll") || name.strip_suffix("_data") == Some(stem)
        };
        if beside.iter().any(|name| unity(&lower(name.as_ref()))) {
            return Some(Engine::Unity);
        }
        let ends = ["-win64-shipping", "-wingdk-shipping", "-win32-shipping"];
        ends.iter().any(|end| stem.ends_with(end)).then_some(Engine::Unreal)
    }

    /// RenoDX's mod for its games, for one that no list names.
    pub fn general_mod(self) -> Mod {
        let (name, section) = match self {
            Engine::Unity => ("Unity Engine mod for most Unity games", "unity-engine"),
            Engine::Unreal => ("Unreal Engine mod for most Unreal games", "multi-game-mods"),
        };
        Mod {
            source: Source::RenoDx,
            name: name.into(),
            group: "engine".into(),
            link: format!("https://github.com/clshortfuse/renodx/wiki/Mods#{section}"),
            in_progress: false,
            warning: String::new(),
        }
    }
}
