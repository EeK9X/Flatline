//! The settings file: the app's settings first, then one `[game.exe]` part for each game with choices of its own. One
//! file, so saving is one step and the copy outside the folder always has everything.

use crate::rules::{Rule, Rules};
use crate::settings::Settings;

/// Lines that only Flatline's settings have; one is enough to know the file is ours.
const MARKS: [&str; 3] = ["overlayitemsversion=", "overlayitems=", "limiterdefaults="];

pub fn is_ours(text: &str) -> bool {
    app_part(text).lines().any(|line| {
        let line = line.trim_start().to_ascii_lowercase();
        MARKS.iter().any(|mark| line.starts_with(mark))
    })
}

pub fn read(text: &str) -> (Settings, Rules) {
    let mut rules = Rules::default();
    for (exe, part) in game_parts(text) {
        // The part's name counts when its "exe" line is gone.
        let read = Rule::read(part).or_else(|| Rule::read(&format!("exe={exe}\n{part}")));
        if let Some((exe, rule)) = read {
            rules.set(&exe, rule);
        }
    }
    (Settings::read(app_part(text)), rules)
}

pub fn write(settings: &Settings, rules: &Rules) -> String {
    let mut out = settings.write();
    for (exe, rule) in rules.iter() {
        out += &format!("\n[{exe}]\n");
        for line in rule.write(exe).lines().filter(|line| !line.starts_with('#')) {
            out += line;
            out.push('\n');
        }
    }
    out
}

/// Where the first `[part]` starts.
fn first_part(text: &str) -> usize {
    if text.starts_with('[') { 0 } else { text.find("\n[").map_or(text.len(), |at| at + 1) }
}

fn app_part(text: &str) -> &str {
    &text[..first_part(text)]
}

fn game_parts(text: &str) -> impl Iterator<Item = (&str, &str)> {
    let mut rest = &text[first_part(text)..];
    std::iter::from_fn(move || {
        let line = rest.strip_prefix('[')?;
        let end = line.find("\n[").map_or(line.len(), |at| at + 1);
        rest = &line[end..];
        let (head, body) = line[..end].split_once('\n').unwrap_or((&line[..end], ""));
        Some((head.trim_end().trim_end_matches(']'), body))
    })
}
