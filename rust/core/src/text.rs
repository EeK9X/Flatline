//! Text helpers: lists in settings, numbers from files, sentence endings and even line breaks.

use std::collections::BTreeSet;

/// File names and settings keys compare without case, for the letters A to Z only.
pub fn lower(text: &str) -> String {
    text.to_ascii_lowercase()
}

/// The part after the last slash of either kind.
pub fn file_name(path: &str) -> &str {
    path.rsplit(['\\', '/']).next().unwrap_or(path)
}

/// The items of a list setting: commas, semicolons or one per line.
pub fn items(list: &str) -> impl Iterator<Item = &str> {
    list.split([',', ';', '\n', '\r']).map(str::trim).filter(|item| !item.is_empty())
}

/// `items`, lower case.
pub fn split_list(list: &str) -> Vec<String> {
    items(list).map(lower).collect()
}

/// The list without `item` (any case), lower case, joined by ", ".
pub fn remove_from_list(list: &str, item: &str) -> String {
    let remove = lower(item.trim());
    let kept: Vec<String> = split_list(list).into_iter().filter(|entry| *entry != remove).collect();
    kept.join(", ")
}

/// Adds a name to a list setting, or takes it out when it is there (any case). True when it was added.
pub fn toggle_list_item(list: &mut String, name: &str) -> bool {
    let name = name.trim();
    if name.is_empty() {
        return false;
    }
    let all: Vec<&str> = items(list).collect();
    let mut kept: Vec<&str> = all.iter().copied().filter(|item| !item.eq_ignore_ascii_case(name)).collect();
    let added = kept.len() == all.len();
    if added {
        kept.push(name);
    }
    let joined = kept.join(", ");
    *list = joined;
    added
}

/// "Apps that flicker": lower case, no repeats, at most `max`. The common apps except those the user hid, then the
/// apps the user added, then any app the driver still has set, so a hidden one stays visible until it is undone.
pub fn flicker_app_list(
    common: &[&str],
    added: &str,
    hidden: &str,
    fixed: &BTreeSet<String>,
    max: usize,
) -> Vec<String> {
    let hidden = split_list(hidden);
    let shown = common.iter().map(|exe| lower(exe.trim())).filter(|exe| !hidden.contains(exe) || fixed.contains(exe));
    let mut list: Vec<String> = Vec::new();
    for exe in shown.chain(split_list(added)).chain(fixed.iter().map(|exe| lower(exe.trim()))) {
        if list.len() < max && !exe.is_empty() && !list.contains(&exe) {
            list.push(exe);
        }
    }
    list
}

/// The number a text starts with ("1920p" is 1920), after any spaces.
pub fn leading_int(text: &str) -> Option<i64> {
    let text = text.trim_start();
    let digits = text.strip_prefix(['+', '-']).unwrap_or(text);
    let end = digits.find(|c: char| !c.is_ascii_digit()).unwrap_or(digits.len());
    let sign = text.len() - digits.len();
    text[..sign + end].parse().ok()
}

/// A whole number and nothing else, held between `low` and `high`; `fallback` when it isn't one.
pub fn int_in(text: &str, fallback: i32, low: i32, high: i32) -> i32 {
    match text.trim_start().parse::<i64>() {
        Ok(value) => value.clamp(low.into(), high.into()) as i32,
        Err(_) => fallback,
    }
}

/// "3840x2160" (x, X or ×), each side 1 to 32768.
pub fn parse_dimensions(text: &str) -> Option<(i32, i32)> {
    let (width, height) = text.split_once(['x', 'X', '×'])?;
    let side = |part| leading_int(part).filter(|n| (1..=32768).contains(n)).map(|n| n as i32);
    Some((side(width)?, side(height)?))
}

/// Tooltips: every line ends a sentence, so one without . : ? ! or an ellipsis at its end gets a period.
pub fn end_sentences(text: &str) -> String {
    let line = |line: &str| {
        let line = line.trim_end_matches([' ', '\r', '\t']);
        let ended = line.is_empty() || line.ends_with(['.', ':', '?', '!', '…']);
        if ended { line.to_owned() } else { format!("{line}.") }
    };
    text.split('\n').map(line).collect::<Vec<_>>().join("\n")
}

const BULLET: &str = "• ";

/// Breaks each line wider than `max_width` into as many lines as a plain wrap gives, but as even as possible.
/// A bullet's further lines start under its text. `short_last` below 1 evens out only lines whose plain wrap would end
/// on a line narrower than that share of the width (dialogs use 0.4); the others keep the plain wrap.
pub fn balance_wrap(text: &str, max_width: i32, measure: &dyn Fn(&str) -> i32, short_last: f64) -> String {
    if max_width <= 0 {
        return text.to_owned();
    }
    let mut out: Vec<String> = Vec::new();
    for line in text.split('\n') {
        if measure(line) <= max_width {
            out.push(line.to_owned());
            continue;
        }
        let words = words_of(line);
        if words.len() < 2 {
            out.push(line.to_owned());
            continue;
        }
        let mut indent = String::new();
        if line.starts_with(BULLET) {
            let bullet = measure(BULLET);
            // The limit covers a font whose space has no width.
            while indent.len() < 64 && measure(&format!("{indent} ")) <= bullet {
                indent.push(' ');
            }
        }
        let wrap = |width: i32| {
            let mut wrapped = Vec::new();
            let mut current = words[0].clone();
            for word in &words[1..] {
                let candidate = format!("{current} {word}");
                if measure(&candidate) <= width {
                    current = candidate;
                } else {
                    wrapped.push(std::mem::replace(&mut current, format!("{indent}{word}")));
                }
            }
            wrapped.push(current);
            wrapped
        };
        let plain = wrap(max_width);
        let last_width = plain.last().map_or(0, |last| measure(last));
        if plain.len() < 2 || f64::from(last_width) >= short_last * f64::from(max_width) {
            out.extend(plain);
            continue;
        }
        // The narrowest width that still needs no more lines: the lines come out even.
        let (mut low, mut high) = (1, max_width);
        while low < high {
            let mid = low + (high - low) / 2;
            if wrap(mid).len() <= plain.len() { high = mid } else { low = mid + 1 }
        }
        out.extend(wrap(high));
    }
    out.join("\n")
}

/// The words of a line. Menu paths stay in one piece: "Settings > Limiter" never breaks at the ">".
fn words_of(line: &str) -> Vec<String> {
    let mut words: Vec<String> = Vec::new();
    let mut parts = line.split(' ').filter(|word| !word.is_empty()).peekable();
    while let Some(part) = parts.next() {
        match words.last_mut() {
            Some(last) if part == ">" && parts.peek().is_some() => {
                last.push_str(" > ");
                last.push_str(parts.next().unwrap_or_default());
            }
            _ => words.push(part.to_owned()),
        }
    }
    words
}

/// Dashes from `left` up to `right`, as (left, right), all the same whole-pixel size. Windows' dashed pens round each
/// one on its own.
pub fn dash_bars(left: i32, right: i32, dash: i32, gap: i32) -> Vec<(i32, i32)> {
    let step = (dash + gap).max(1);
    let mut bars = Vec::new();
    let mut x = left;
    while x < right {
        bars.push((x, (x + dash).min(right)));
        x += step;
    }
    bars
}

/// The width of a sample line of `count` whole dashes.
pub const fn dashed_width(count: i32, dash: i32, gap: i32) -> i32 {
    count * dash + (count - 1) * gap
}

/// The text size slider's stops; 100% is the default and the exact middle.
pub const TEXT_SIZES: [i32; 5] = [70, 85, 100, 125, 150];

/// A saved text size as one of the stops. 175% and 200%, which versions 1.73 and 1.74 had, give 150%.
pub fn text_size_from(percent: i32) -> i32 {
    match percent {
        175 | 200 => 150,
        size if TEXT_SIZES.contains(&size) => size,
        _ => 100,
    }
}
