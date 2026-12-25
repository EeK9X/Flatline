//! Anti-cheat detection. Flatline's limiter loads a DLL into the game, the way RTSS and Special K do. Anti-cheat systems
//! can treat that as cheating, so Flatline refuses when a game shows any sign of one, and offers the NVIDIA driver cap.
//!
//! Signs, all by name only: the game's executable (online games whose anti-cheat leaves no files), modules loaded in the
//! game, and files next to the game and up to three folders above it.

use crate::text::{file_name, lower};

/// How the names of the DLLs start that anti-cheat systems load into the game.
const MODULE_PREFIXES: [(&str, &str); 19] = [
    ("easyanticheat", "Easy Anti-Cheat"),
    ("eosanticheat", "Easy Anti-Cheat"),
    ("beclient", "BattlEye"),
    ("battleye", "BattlEye"),
    ("ace-", "Anti-Cheat Expert"),
    ("sguard", "Anti-Cheat Expert"),
    ("npgg", "nProtect GameGuard"),
    ("gameguard", "nProtect GameGuard"),
    ("xhunter", "XIGNCODE3"),
    ("x3.xem", "XIGNCODE3"),
    ("pbcl", "PunkBuster"),
    ("pbsv", "PunkBuster"),
    ("faceit", "FACEIT"),
    ("equ8", "EQU8"),
    ("mhyprot", "miHoYo anti-cheat"),
    ("mhypbase", "miHoYo anti-cheat"),
    ("ehsvc", "AhnLab HackShield"),
    ("vgk", "Riot Vanguard"),
    ("anticheat", "anti-cheat"),
];

/// Files and folders near the game, whole names.
const NEARBY: [(&str, &str); 16] = [
    ("easyanticheat", "Easy Anti-Cheat"),
    ("easyanticheat_eos", "Easy Anti-Cheat"),
    ("easyanticheat_eos_setup.exe", "Easy Anti-Cheat"),
    ("easyanticheat_setup.exe", "Easy Anti-Cheat"),
    ("start_protected_game.exe", "Easy Anti-Cheat"),
    ("battleye", "BattlEye"),
    ("beservice.exe", "BattlEye"),
    ("beservice_x64.exe", "BattlEye"),
    ("anticheatexpert", "Anti-Cheat Expert"),
    ("gameguard", "nProtect GameGuard"),
    ("gameguard.des", "nProtect GameGuard"),
    ("xigncode", "XIGNCODE3"),
    ("punkbuster", "PunkBuster"),
    ("equ8", "EQU8"),
    ("mhypbase.dll", "miHoYo anti-cheat"),
    ("faceit", "FACEIT"),
];

/// Online games whose anti-cheat lives outside the game folder (VAC, Vanguard, Ricochet, Warden), or that are online only.
const GAMES: [(&str, &str); 30] = [
    ("cs2.exe", "Valve Anti-Cheat"),
    ("csgo.exe", "Valve Anti-Cheat"),
    ("dota2.exe", "Valve Anti-Cheat"),
    ("tf_win64.exe", "Valve Anti-Cheat"),
    ("tf.exe", "Valve Anti-Cheat"),
    ("left4dead2.exe", "Valve Anti-Cheat"),
    ("deadlock.exe", "Valve Anti-Cheat"),
    ("project8.exe", "Valve Anti-Cheat"),
    ("valorant-win64-shipping.exe", "Riot Vanguard"),
    ("valorant.exe", "Riot Vanguard"),
    ("league of legends.exe", "Riot Vanguard"),
    ("cod.exe", "Ricochet"),
    ("cod24-cod.exe", "Ricochet"),
    ("blackops6.exe", "Ricochet"),
    ("modernwarfare.exe", "Ricochet"),
    ("overwatch.exe", "Warden"),
    ("wow.exe", "Warden"),
    ("destiny2.exe", "BattlEye"),
    ("r5apex.exe", "Easy Anti-Cheat"),
    ("r5apex_dx12.exe", "Easy Anti-Cheat"),
    ("fortniteclient-win64-shipping.exe", "Easy Anti-Cheat"),
    ("rainbowsix.exe", "BattlEye"),
    ("rainbowsix_be.exe", "BattlEye"),
    ("tslgame.exe", "BattlEye"),
    ("gta5.exe", "BattlEye"),
    ("gta5_enhanced.exe", "BattlEye"),
    ("escapefromtarkov.exe", "BattlEye"),
    ("marvel-win64-shipping.exe", "Anti-Cheat Expert"),
    ("thefinals.exe", "Easy Anti-Cheat"),
    ("robloxplayerbeta.exe", "Hyperion"),
];

/// The anti-cheat's name ("Easy Anti-Cheat"), or None. Case doesn't matter, and any name may be a path.
pub fn detect<S: AsRef<str>>(exe: &str, modules: &[S], nearby: &[S]) -> Option<&'static str> {
    let exe = lower(file_name(exe));
    let whole =
        |list: &[(&str, &'static str)], name: &str| list.iter().find(|(sign, _)| *sign == name).map(|(_, ac)| *ac);
    let module = |path: &S| {
        let name = lower(file_name(path.as_ref()));
        MODULE_PREFIXES.iter().find(|(prefix, _)| name.starts_with(prefix)).map(|(_, ac)| *ac)
    };
    whole(&GAMES, &exe)
        .or_else(|| modules.iter().find_map(module))
        .or_else(|| nearby.iter().find_map(|entry| whole(&NEARBY, &lower(file_name(entry.as_ref())))))
}

/// What to ask before the HDR fixes or SDR to HDR is turned on for a game. Both load into it, whatever limiter it uses.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LoadAsk {
    /// Told before in this game.
    Nothing,
    /// Nothing found: say once per game that it loads into the game.
    FirstTime,
    /// The user allowed Flatline's limiter in spite of anti-cheat: each feature asks on its own, every time.
    Risk,
    /// Anti-cheat found: it can't be used.
    Refuse,
}

pub fn load_ask(found: bool, anti_cheat_override: bool, told_before: bool) -> LoadAsk {
    match (anti_cheat_override, found, told_before) {
        (true, _, _) => LoadAsk::Risk,
        (_, true, _) => LoadAsk::Refuse,
        (_, _, true) => LoadAsk::Nothing,
        _ => LoadAsk::FirstTime,
    }
}
