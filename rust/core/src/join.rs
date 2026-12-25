//! When ReShade or another tool wraps a game's swap chains, the limiter can't join that game while it runs, so it joins
//! it as it starts.

use crate::rules::{CapMode, Method, Rule};

/// How the DLL found the game's Present (`PacerBlock::dxgi_join`).
pub const WAITING: i32 = 1;
pub const FOUND: i32 = 2;

/// The game was marked (`Rule::join_at_start`), uses Flatline's limiter and has a cap.
pub fn joins_at_start(rule: &Rule, default_method: Method) -> bool {
    let method = if rule.method == Method::Default { default_method } else { rule.method };
    rule.join_at_start && method == Method::Flatline && rule.mode != CapMode::Off
}

/// Why the limiter isn't in the game yet. `wrapper`: "ReShade" or a file name; empty when unknown.
pub fn wait_text(wrapper: &str) -> String {
    let tool = if wrapper.is_empty() { "Another tool" } else { wrapper };
    format!(
        "{tool} is in this game, so Flatline's limiter can only join the game as it starts. \
         Restart the game with Flatline running; from then on Flatline joins it at the start."
    )
}

/// The report's line for `PacerBlock::dxgi_join`.
pub fn report_text(join: i32, wrapper: &str) -> String {
    let tool = if wrapper.is_empty() { "another tool" } else { wrapper };
    match join {
        WAITING => format!("waiting for the game to make a swap chain ({tool} wraps them; restart the game)"),
        FOUND => format!("found when the game made its swap chain ({tool} wraps them)"),
        _ => "probe".into(),
    }
}
