//! HDR mods for the game, found on the internet: RenoDX's and Luma's own lists on GitHub, read when the user asks.

use appkit::net::{self, NetError};
use appkit::{AppInfo, fsx};
use flatline_core::hdr::{Engine, Mod, Source, game_names_from_path, match_mods, parse_mods};
use flatline_core::text::file_name;
use std::path::Path;
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};

struct List {
    source: Source,
    name: &'static str,
    url: &'static str,
    page: &'static str,
}

const LISTS: [List; 2] = [
    List {
        source: Source::RenoDx,
        name: "RenoDX",
        url: "https://raw.githubusercontent.com/wiki/clshortfuse/renodx/Mods.md",
        page: "https://github.com/clshortfuse/renodx/wiki/Mods",
    },
    List {
        source: Source::Luma,
        name: "Luma",
        url: "https://raw.githubusercontent.com/wiki/Filoppi/Luma-Framework/Home.md",
        page: "https://github.com/Filoppi/Luma-Framework/wiki",
    },
];
/// The lists are far below 1 MB.
const MAX_BYTES: usize = 4 << 20;
/// `Mod::group` of a button that opens a whole list. `Engine::general_mod` has "engine".
const WHOLE_LIST: &str = "list";

/// The game to look up.
pub struct Wanted {
    pub exe: String,
    /// Its window's title; may be empty.
    pub title: String,
    /// Its exe; empty when it isn't running.
    pub path: String,
}

/// The answer for one game.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Found {
    pub exe: String,
    pub message: String,
    pub mods: Vec<Mod>,
}

/// Each list once it was read. One that couldn't be read stays None, so the next look asks for it again.
type Lists = [Option<Vec<Mod>>; LISTS.len()];

#[derive(Default)]
struct State {
    lists: Lists,
    busy: bool,
    found: Option<Found>,
}

#[derive(Clone, Default)]
pub struct Finder(Arc<Mutex<State>>);

impl Finder {
    fn lock(&self) -> MutexGuard<'_, State> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }

    pub fn busy(&self) -> bool {
        self.lock().busy
    }

    /// The answer, once.
    pub fn take(&self) -> Option<Found> {
        self.lock().found.take()
    }

    /// Looks the game up on a thread of its own; `done` runs there when the answer is ready.
    pub fn find(&self, info: &AppInfo, game: Wanted, done: impl FnOnce() + Send + 'static) {
        if std::mem::replace(&mut self.lock().busy, true) {
            return;
        }
        let agent = format!("{}/{}", info.id, info.version);
        let me = self.clone();
        let thread = std::thread::Builder::new().name("hdr mods".into()).spawn(move || {
            let mut lists = std::mem::take(&mut me.lock().lists);
            let stop = AtomicBool::new(false);
            let found = look_up(&mut lists, &game, &mut |url| {
                net::get(&agent, url, "", MAX_BYTES, &stop, &mut |_, _| {}).map_err(in_words)
            });
            *me.lock() = State { lists, busy: false, found: Some(found) };
            done();
        });
        if thread.is_err() {
            self.lock().busy = false;
        }
    }
}

fn in_words(e: NetError) -> String {
    match e {
        NetError::Status(403 | 429) => "GitHub is limiting requests right now.".into(),
        NetError::Status(404) => "It may have moved.".into(),
        NetError::Status(n) => format!("GitHub answered with error {n}."),
        NetError::NoAnswer(n) => format!("Couldn't reach GitHub. Check your internet connection. (Error {n})"),
        NetError::TooLarge => "The answer from GitHub is too large.".into(),
        NetError::Stopped | NetError::BadAddress => "Stopped.".into(),
    }
}

fn look_up(lists: &mut Lists, game: &Wanted, fetch: &mut dyn FnMut(&str) -> Result<Vec<u8>, String>) -> Found {
    let mut failed: Vec<(&str, String)> = Vec::new();
    for (mods, list) in lists.iter_mut().zip(&LISTS).filter(|(mods, _)| mods.is_none()) {
        match fetch(list.url).map(|bytes| parse_mods(&fsx::decode_text(&bytes), list.source, list.page)) {
            Ok(read) if read.is_empty() => failed.push((list.name, "It may have moved.".into())),
            Ok(read) => *mods = Some(read),
            Err(why) => failed.push((list.name, why)),
        }
    }
    let mut out = Found { exe: game.exe.clone(), ..Found::default() };
    let read: Vec<&str> = lists.iter().zip(&LISTS).filter(|(mods, _)| mods.is_some()).map(|(_, l)| l.name).collect();
    if read.is_empty() {
        let why = failed.first().map_or("", |(_, why)| why);
        out.message = format!("The mod lists couldn't be read. {why} Try again later.");
        return out;
    }

    let stem = file_name(&game.exe);
    let stem = stem.rsplit_once('.').map_or(stem, |(stem, _)| stem);
    let mut names = vec![game.title.as_str(), stem];
    names.extend(game_names_from_path(&game.path));
    names.retain(|name| !name.is_empty());
    let name = names.first().copied().unwrap_or(&game.exe);
    let all: Vec<Mod> = lists.iter().flatten().flatten().cloned().collect();
    out.mods = match_mods(&all, &names).into_iter().cloned().collect();
    out.message = match (out.mods.len(), engine(&game.path)) {
        (0, Some(engine)) => {
            out.mods.push(engine.general_mod());
            format!(
                "No mod made for {name} is listed. It's a {} game, so RenoDX's mod for that engine may work: its page \
                 lists the games it's been tried with and the settings they need.",
                engine.name()
            )
        }
        (0, None) => {
            format!("No {} mod found for {name}. The lists may use another name: open them to look.", read.join(" or "))
        }
        (n, _) => format!(
            "{} found for {name}. Each button opens the mod's page or its list, where the download is. Install with the \
             mod's own steps, or with ReShade HDR Installer.",
            if n == 1 { "1 mod".into() } else { format!("{n} mods") }
        ),
    };
    if out.mods.iter().all(|m| m.group == "engine") {
        out.mods.extend(LISTS.map(|list| Mod {
            source: list.source,
            name: format!("Open the {} mod list", list.name),
            group: WHOLE_LIST.into(),
            link: list.page.into(),
            in_progress: false,
            warning: String::new(),
        }));
    }
    for (list, why) in failed {
        out.message += &format!(
            " The {list} list couldn't be read, so its mods aren't included. {why} Click Find HDR mods to try it again."
        );
    }
    out
}

/// The engine the game is made with, from the files next to its exe.
fn engine(path: &str) -> Option<Engine> {
    let folder = Path::new(path).parent().filter(|_| !path.is_empty())?;
    // A folder with more files than this is no game's own.
    let beside: Vec<String> = std::fs::read_dir(folder)
        .into_iter()
        .flatten()
        .flatten()
        .take(400)
        .map(|entry| entry.file_name().to_string_lossy().into_owned())
        .collect();
    Engine::detect(path, &beside)
}

const fn source_name(source: Source) -> &'static str {
    match source {
        Source::RenoDx => "RenoDX",
        Source::Luma => "Luma",
    }
}

/// A mod's button.
pub fn label(m: &Mod) -> String {
    if m.group == WHOLE_LIST {
        return m.name.clone();
    }
    let group = if m.group.is_empty() || m.group == "engine" { String::new() } else { format!(" ({})", m.group) };
    let progress = if m.in_progress { ", in progress" } else { "" };
    format!("{}: {}{group}{progress}", source_name(m.source), m.name)
}

/// What the lists warn about for these mods, such as online bans. One line each.
pub fn warnings(mods: &[Mod]) -> String {
    let lines = mods.iter().filter(|m| !m.warning.is_empty());
    lines.map(|m| format!("{}: {}: {}", source_name(m.source), m.name, m.warning)).collect::<Vec<_>>().join("\n")
}

#[cfg(test)]
mod tests {
    use super::*;

    const RENO: &str = "## Completed Mods\n| Name | Status |\n|---|---|\n\
        | Sample Racer | [Page](https://github.com/a/b) |\n| Other Game 2 | [Page](https://github.com/a/c) |\n";
    const LUMA: &str = "## List\n| Name | Notes |\n|---|---|\n| Sample Racer | Can get you banned online |\n";

    fn game(title: &str) -> Wanted {
        Wanted { exe: "SampleRacer.exe".into(), title: title.into(), path: String::new() }
    }

    fn both(url: &str) -> Result<Vec<u8>, String> {
        Ok(if url == LISTS[0].url { RENO } else { LUMA }.as_bytes().to_vec())
    }

    #[test]
    fn finds_the_games_mods_and_reads_each_list_once() {
        let (mut lists, mut asked) = (Lists::default(), 0);
        let mut fetch = |url: &str| {
            asked += 1;
            both(url)
        };
        let found = look_up(&mut lists, &game("Sample Racer"), &mut fetch);
        assert_eq!(found.exe, "SampleRacer.exe");
        assert!(found.message.starts_with("2 mods found for Sample Racer. Each button"), "{}", found.message);
        assert_eq!(found.mods.iter().map(label).collect::<Vec<_>>(), ["RenoDX: Sample Racer", "Luma: Sample Racer"]);
        assert_eq!(warnings(&found.mods), "Luma: Sample Racer: Can get you banned online");
        look_up(&mut lists, &game("Sample Racer"), &mut fetch);
        assert_eq!(asked, 2);
    }

    #[test]
    fn an_unknown_game_gets_the_lists_themselves() {
        let unknown = Wanted { exe: "Zebra.exe".into(), title: String::new(), path: String::new() };
        let found = look_up(&mut Lists::default(), &unknown, &mut both);
        assert_eq!(
            found.message,
            "No RenoDX or Luma mod found for Zebra. The lists may use another name: open them to look."
        );
        assert_eq!(
            found.mods.iter().map(label).collect::<Vec<_>>(),
            LISTS.map(|l| format!("Open the {} mod list", l.name))
        );
    }

    #[test]
    fn a_list_that_failed_is_said_and_asked_for_again() {
        let mut lists = Lists::default();
        let mut half = |url: &str| if url == LISTS[1].url { Err("No answer.".to_owned()) } else { both(url) };
        let found = look_up(&mut lists, &game("Sample Racer"), &mut half);
        assert_eq!(found.mods.len(), 1);
        assert!(found.message.contains("The Luma list couldn't be read"), "{}", found.message);
        assert!(lists[0].is_some() && lists[1].is_none());
        let mut asked = Vec::new();
        let found = look_up(&mut lists, &game("Sample Racer"), &mut |url| {
            asked.push(url.to_owned());
            both(url)
        });
        assert_eq!((asked, found.mods.len()), (vec![LISTS[1].url.to_owned()], 2));
    }

    #[test]
    fn nothing_readable_is_no_answer_about_the_game() {
        for answer in [Err("No answer.".to_owned()), Ok(b"<html>moved</html>".to_vec())] {
            let mut lists = Lists::default();
            let found = look_up(&mut lists, &game(""), &mut |_| answer.clone());
            assert!(found.message.starts_with("The mod lists couldn't be read."), "{}", found.message);
            assert!(found.mods.is_empty() && lists.iter().all(Option::is_none));
        }
    }
}
