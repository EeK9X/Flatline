//! The C++ version and this one get the same input and must give the same answers.
//!
//! `../compare/build.sh <folder>` builds the C++ side; FLATLINE_OLD names the program it makes. Without it this test
//! has nothing to compare with and says so.

mod common;

use common::{Cases, Fields, Random, joined};
use flatline_core::latency::Metric;
use flatline_core::rules::{CapMode, DriverBackup, Highlights, Method, Pacing, Rule, TargetWatch};
use flatline_core::settings::Settings;
use flatline_core::*;
use std::collections::BTreeSet;
use std::fmt::Write as _;

#[test]
fn answers_match_the_cpp_version() {
    let Ok(old) = std::env::var("FLATLINE_OLD") else {
        println!("FLATLINE_OLD isn't set: nothing compared.");
        return;
    };
    let mut cases = Cases::default();
    let mut r = Random::new();
    for _ in 0..4000 {
        texts(&mut cases, &mut r);
        games_and_paths(&mut cases, &mut r);
        rules_and_keys(&mut cases, &mut r);
        overlay(&mut cases, &mut r);
        settings_file(&mut cases, &mut r);
    }
    for _ in 0..300 {
        gsync_model(&mut cases, &mut r);
        latencies(&mut cases, &mut r);
    }
    tables(&mut cases);

    cases.compare(&old);
}

const NAMES: [&str; 28] = [
    "game.exe",
    "Game.EXE",
    "chrome.exe",
    "Discord.exe",
    "explorer.exe",
    "rpcs3.exe",
    "retroarch.exe",
    "Hogwarts-Win64-Shipping.exe",
    "-win64-shipping.exe",
    "valorant.exe",
    "r5apex.exe",
    "cs2.exe",
    "escapefromtarkov.exe",
    "obs64.exe",
    "steam.exe",
    "chrome",
    "",
    ".exe",
    "my game.exe",
    "notepad.exe",
    "photoshop.exe",
    "devenv.exe",
    "BlackOps6.exe",
    "FortniteClient-Win64-Shipping.exe",
    "pcsx2-qt.exe",
    "dolphin.exe",
    "vlc.exe",
    "a",
];
const FOLDERS: [&str; 16] = [
    "",
    "C:\\",
    "C:\\Windows\\",
    "c:/windows/system32/",
    "C:\\WindowsApps\\",
    "D:\\SteamLibrary\\steamapps\\common\\Game\\",
    "D:\\Games\\Project\\Binaries\\Win64\\",
    "D:\\Games\\bin\\x64\\",
    "C:\\Program Files\\Epic Games\\X\\",
    "\\\\server\\share\\",
    "\\\\?\\C:\\Games\\",
    "C:\\XboxGames\\Y\\Content\\",
    "E:\\binaries\\win64\\",
    "C:\\Games\\..\\Windows\\",
    "games\\",
    "C:\\ProgramData\\NVIDIA\\NGX\\models\\dlss\\versions\\20317184\\files\\",
];
const MODULES: [&str; 44] = [
    "d3d11.dll",
    "D3D12.dll",
    "vulkan-1.dll",
    "opengl32.dll",
    "xinput1_4.dll",
    "xinput1_3.dll",
    "sdl2.dll",
    "sdl3.dll",
    "dinput8.dll",
    "steam_api64.dll",
    "UnityPlayer.dll",
    "fmod.dll",
    "nvngx_dlss.dll",
    "nvngx_dlssg.dll",
    "nvngx_dlssd.dll",
    "sl.interposer.dll",
    "sl.reflex.dll",
    "sl.pcl.dll",
    "sl.dlss_g.dll",
    "nvlowlatencyvk.dll",
    "NVUnityPlugin.dll",
    "libxess.dll",
    "libxess_fg.dll",
    "libxess_dx11.dll",
    "amd_fidelityfx_dx12.dll",
    "amd_fidelityfx_vk.dll",
    "amd_fidelityfx_loader_dx12.dll",
    "amd_fidelityfx_upscaler_dx12.dll",
    "amd_fidelityfx_framegeneration_dx12.dll",
    "ffx_fsr2_api_x64.dll",
    "ffx_fsr2_api_dx12_x64.dll",
    "ffx_fsr3upscaler_x64.dll",
    "ffx_fsr3_x64.dll",
    "ffx_frameinterpolation_x64.dll",
    "easyanticheat_x64.dll",
    "EasyAntiCheat_EOS.dll",
    "beclient_x64.dll",
    "bedaisy.sys",
    "kernel32.dll",
    "user32.dll",
    "nvngx.dll",
    "_nvngx.dll",
    "nvngx_dlss_310.dll",
    "",
];
const STORE_FILES: [&str; 7] = [
    "C:\\ProgramData\\NVIDIA\\NGX\\models\\dlss\\versions\\20317184\\files\\160_E658700.bin",
    "C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssd\\versions\\20317185\\files\\160_E658700.bin",
    "C:/ProgramData/NVIDIA/NGX/models/dlssg/versions/20316929/files/160_E658700.bin",
    "C:\\ngx\\models\\dlss\\versions\\0\\files\\x.bin",
    "C:\\ngx\\models\\dlss\\versions\\1234567890\\files\\x.bin",
    "C:\\ngx\\models\\dlss\\versions\\",
    "C:\\ngx\\models\\nvsdk\\versions\\20317184",
];

fn path(r: &mut Random) -> String {
    format!("{}{}", r.pick(&FOLDERS), r.pick(&NAMES))
}

fn modules(r: &mut Random) -> Vec<String> {
    (0..r.int(0, 7))
        .map(|_| {
            if r.chance(6) {
                (*r.pick(&STORE_FILES)).to_owned()
            } else {
                let module = *r.pick(&MODULES);
                let module = if r.chance(10) { r.damage(module).replace('\n', "") } else { module.into() };
                format!("{}{module}", if r.chance(2) { "" } else { r.pick(&FOLDERS) })
            }
        })
        .collect()
}

fn list(r: &mut Random) -> String {
    let names = r.some(&NAMES, 5);
    let gap = *r.pick(&[", ", ",", ";", "\n", "\r\n", " , ,"]);
    let list = names.join(gap);
    if r.chance(4) { r.damage(&list) } else { list }
}

fn texts(c: &mut Cases, r: &mut Random) {
    let (a, b) = (list(r), list(r));
    let name = *r.pick(&NAMES);
    c.ask("lower", &[&a], text::lower(&a));
    c.ask("list", &[&a], text::split_list(&a).iter().fold(Fields::new(), |f, item| f.text(item)).0);
    c.ask("unlist", &[&a, &name], text::remove_from_list(&a, name));
    let mut toggled = a.clone();
    let added = text::toggle_list_item(&mut toggled, name);
    c.ask("toggle", &[&a, &name], Fields::new().flag(added).text(toggled).0);
    let (common, fixed) = (r.some(&NAMES[..12], 4), r.some(&NAMES[..15], 3));
    let fixed: BTreeSet<String> = fixed.into_iter().map(text::lower).collect();
    let most = r.int(0, 8);
    let shown = text::flicker_app_list(&common, &a, &b, &fixed, most as usize);
    let fixed: Vec<&str> = fixed.iter().map(String::as_str).collect();
    c.ask(
        "flicker",
        &[&joined(&common), &a, &b, &joined(&fixed), &most],
        shown.iter().fold(Fields::new(), |f, item| f.text(item)).0,
    );
    let size = format!("{}{}{}", r.int(-5, 40000), r.pick(&["x", "X", " x ", "×", "*", "xx"]), r.int(0, 9000));
    let size = if r.chance(2) { size } else { r.damage(&size) };
    c.ask(
        "size",
        &[&size],
        text::parse_dimensions(&size).map_or(String::new(), |(w, h)| Fields::new().raw(w).raw(h).0),
    );
    let words = r.some(
        &[
            "a", "Settings", ">", "Limiter", "in", "• ", "\n", "\n\n", "iii.", "WWWW", "it's", "done?", "…", " ",
            "on:", "\t",
        ],
        18,
    );
    let prose = words.join(r.pick(&[" ", " ", ""]));
    c.ask("sentences", &[&prose], text::end_sentences(&prose));
    let width = r.int(0, 200);
    let short = *r.pick(&["1", "0.4"]);
    let measure = |s: &str| {
        s.chars()
            .map(|c| match c {
                ' ' => 4,
                'i' | '.' => 3,
                'W' => 11,
                _ => 7,
            })
            .sum()
    };
    c.ask(
        "wrap",
        &[&prose, &width, &short],
        text::balance_wrap(&prose, width as i32, &measure, short.parse().unwrap()),
    );
    let size = r.int(60, 210);
    c.ask("textsize", &[&size], text::text_size_from(size as i32));
    let (left, right, dash, gap) = (r.int(-9, 50), r.int(-9, 200), r.int(1, 12), r.int(0, 9));
    let bars = text::dash_bars(left as i32, right as i32, dash as i32, gap as i32);
    c.ask("dashes", &[&left, &right, &dash, &gap], bars.iter().fold(Fields::new(), |f, (a, b)| f.raw(a).raw(b)).0);
}

fn games_and_paths(c: &mut Cases, r: &mut Random) {
    let exe = path(r);
    let folder = if r.chance(2) { *r.pick(&FOLDERS) } else { "C:\\Windows" };
    let (blocked, allowed) = (list(r), list(r));
    let verdict = games::classify(&exe, folder, &text::split_list(&blocked), &text::split_list(&allowed));
    c.ask(
        "verdict",
        &[&exe, &folder, &blocked, &allowed],
        Fields::new().flag(verdict.is_blocked()).text(verdict.text()).0,
    );
    c.ask("nobuiltins", &[&blocked], games::without_built_ins(&blocked));
    let loaded = modules(r);
    let loaded_text = loaded.join("\u{1f}");
    if loaded_text.is_empty() != loaded.is_empty() {
        return;
    }
    let signals = games::game_signals(&exe, &loaded);
    let fields = Fields::new().raw(signals.evidence as i32).raw(signals.weak).text(&signals.sign);
    c.ask(
        "signals",
        &[&exe, &loaded_text],
        fields.flag(games::has_graphics_runtime(&loaded)).flag(games::looks_like_windowed_game(&exe, &loaded)).0,
    );
    let u = upscaler::detect(&loaded);
    let fields = Fields::new().text(u.name).text(&u.module).flag(u.frame_generation).flag(u.ray_reconstruction);
    c.ask("upscaler", &[&loaded_text], fields.flag(u.super_resolution).text(&u.driver_module).0);
    let store = if r.chance(2) { (*r.pick(&STORE_FILES)).to_owned() } else { r.text("0123456789", 10) };
    let store = if r.chance(3) { r.damage(&store) } else { store };
    // Paths with both kinds of slash: this version takes them, the C++ one didn't.
    let store = if store.contains('\\') { store.replace('/', "\\") } else { store };
    c.ask(
        "driverdlss",
        &[&store],
        Fields::new()
            .raw(upscaler::driver_dlss(&store).map_or(0, |d| d as i32 + 1))
            .text(upscaler::driver_folder_version(&store).unwrap_or_default())
            .raw(upscaler::driver_folder_number(&store).unwrap_or(0))
            .0,
    );
    let (files, markers) = (r.int(0, 2), r.chance(5));
    let reflex = reflex::Reflex {
        module: reflex::Sign::from_modules(&loaded),
        in_files: (files > 0).then_some(files == 2),
        markers,
    };
    let support = Fields::new().raw(reflex.supported().map_or(0, |yes| if yes { 1 } else { 2 }));
    let support = match reflex.sign() {
        Some(sign) => support.text(sign.text()),
        None => support,
    };
    c.ask("reflex", &[&loaded_text, &files, &u8::from(markers)], support.0);
    let bytes = r
        .some(&["PCLStats", "Event", "ReflexStats", "TraceLoggingProvider", "P", "R", "x", "\u{6}o", "PCL"], 6)
        .concat();
    c.ask("reflexfile", &[&bytes], u8::from(reflex::in_file(bytes.as_bytes())));
    c.ask("folder", &[&exe], reflex::install_folder(&exe));
    let (game, module) = (text::lower(r.pick(&FOLDERS)), path(r));
    c.ask(
        "ownmodule",
        &[&module, &game, &"c:\\windows\\"],
        u8::from(reflex::is_games_own(&module, &game, "c:\\windows\\")),
    );
    let near = r.some(
        &["EasyAntiCheat", "BattlEye", "easyanticheat_setup.exe", "beservice.exe", "data", "GameGuard", "x\\BattlEye"],
        3,
    );
    c.ask(
        "anticheat",
        &[&exe, &loaded_text, &joined(&near)],
        anticheat::detect(&exe, &loaded.iter().map(String::as_str).collect::<Vec<_>>(), &near).unwrap_or_default(),
    );
    let folder = r_folder(r);
    let (a, b) = (r.damage(folder), path(r));
    c.ask("inside", &[&a, &b], u8::from(paths::is_inside(&a, &b)));
    let b = r.damage(&b);
    c.ask("local", &[&b], u8::from(paths::is_local(&b)));
    let xml = r
        .some(
            &[
                "<Command>",
                "</Command>",
                "&quot;",
                "&amp;lt;",
                "C:\\Program Files\\Flatline\\Flatline.exe",
                " ",
                "\"",
                "&",
                "\n",
            ],
            9,
        )
        .concat();
    c.ask("task", &[&xml], paths::task_command(&xml));
}

fn r_folder(r: &mut Random) -> &'static str {
    r.pick(&FOLDERS)
}

fn mode_number(mode: CapMode) -> i32 {
    match mode {
        CapMode::Off => 0,
        CapMode::Manual => 1,
        CapMode::Recommended => 2,
    }
}

fn method_number(method: Method) -> i32 {
    match method {
        Method::Default => 0,
        Method::Driver => 1,
        Method::Flatline => 2,
        Method::Game => 3,
    }
}

const RULE_VALUES: [(&str, &[&str]); 25] = [
    ("exe", &["game.exe", "Game.exe", "a|b.exe", ""]),
    ("mode", &["manual", "nvidia", "off", "MANUAL"]),
    ("fps", &["60", "141", "0"]),
    ("method", &["driver", "in-game", "flatline", "game", "default"]),
    ("pacing", &["smooth", "low-latency", "default"]),
    ("anticheat-override", &["0", "1"]),
    ("motion", &["off", "crt-beam"]),
    ("motion-fps", &["60"]),
    ("motion-hz", &["120"]),
    ("hdr-fix", &["0", "1"]),
    ("hdr-black-floor", &["0", "1"]),
    ("hdr-tonemap", &["0", "1"]),
    ("hdr-peak", &["800"]),
    ("hdr-brightness", &["120"]),
    ("hdr-game-peak", &["-1", "1000"]),
    ("sdr-hdr", &["0", "1"]),
    ("sdr-hdr-peak", &["600"]),
    ("sdr-hdr-limit", &["0", "1"]),
    ("sdr-hdr-srgb", &["0", "1"]),
    ("sdr-hdr-highlights", &["off", "normal", "bright-colors"]),
    ("join-at-start", &["0", "1"]),
    ("load-cap", &["1"]),
    ("load-cap-low", &["70"]),
    ("load-told", &["0", "1"]),
    ("future", &["x"]),
];

fn number_text(r: &mut Random) -> String {
    match r.int(0, 9) {
        0 => r.pick(&["", " ", "abc", "12abc", "99999999999999999999", "-", "+5", " 7", "1.5", "0x10"]).to_string(),
        1 => r.int(-100_000, 100_000).to_string(),
        _ => r.int(-3, 300).to_string(),
    }
}

fn profile_text(r: &mut Random) -> String {
    let mut out = String::from("# Flatline profile\n");
    for (key, values) in RULE_VALUES {
        if r.chance(4) && key != "exe" {
            continue;
        }
        let value = if r.chance(5) { number_text(r) } else { (*r.pick(values)).to_owned() };
        let _ = write!(out, "{key}={value}{}", r.pick(&["\n", "\n", "\r\n", " \n"]));
    }
    if r.chance(3) { r.damage(&out) } else { out }
}

fn rule_fields(rule: &Rule, with_motion: bool) -> String {
    let highlights = match rule.sdr_hdr_highlights {
        Highlights::Off => 0,
        Highlights::Normal => 1,
        Highlights::BrightColors => 2,
    };
    let pacing = match rule.pacing {
        None => -1,
        Some(Pacing::Smooth) => 0,
        Some(Pacing::LowLatency) => 1,
    };
    let fields = Fields::new()
        .raw(mode_number(rule.mode))
        .raw(rule.fps)
        .raw(method_number(rule.method))
        .raw(pacing)
        .flag(rule.anti_cheat_override)
        .flag(rule.hdr_fix)
        .flag(rule.hdr_black_floor)
        .flag(rule.hdr_tonemap)
        .raw(rule.hdr_peak)
        .raw(rule.hdr_brightness)
        .raw(rule.hdr_game_peak)
        .flag(rule.sdr_hdr)
        .raw(rule.sdr_hdr_peak)
        .flag(rule.sdr_hdr_limit)
        .flag(rule.sdr_hdr_srgb)
        .raw(highlights)
        .flag(rule.join_at_start);
    if with_motion { fields.0 } else { fields.flag(rule.load_told).0 }
}

fn rules_and_keys(c: &mut Cases, r: &mut Random) {
    let profile = profile_text(r);
    let read = Rule::read(&profile);
    let answer = read.as_ref().map_or("none".into(), |(exe, rule)| {
        // Motion clarity isn't in this version: with it on, only the old one says the user was told.
        let motion = rule.other.iter().any(|(k, v)| {
            k == "motion"
                && ["crt-beam", "black-frames", "pulsar", "steady-motion", "display-strobing"]
                    .contains(&text::lower(v).as_str())
        });
        let told = |line: &str| {
            let key = line.split_once('=').map(|(key, _)| text::lower(key));
            key.is_some_and(|key| key == "load-told")
        };
        // An override from before the notice existed turned it off as well.
        let motion = motion && (!rule.anti_cheat_override || profile.split('\n').any(told));
        format!("[{exe}] {}", rule_fields(rule, motion))
    });
    c.ask("profile", &[&profile], answer);
    if let Some((exe, rule)) = &read {
        // What this version writes reads back the same, here and in the C++ version.
        let written = rule.write(exe);
        assert_eq!(Rule::read(&written), Some((exe.clone(), rule.clone())), "{written}");
    }
    let rule = read.map(|(_, rule)| rule).unwrap_or_default();
    let profile = rule.write("game.exe");
    let (mode, fps) = keys::toggle_cap(&rule);
    c.ask("togglecap", &[&profile], Fields::new().raw(mode_number(mode)).raw(fps).0);
    let method = *r.pick(&[Method::Driver, Method::Flatline]);
    c.ask("joins", &[&profile, &method_number(method)], u8::from(join::joins_at_start(&rule, method)));
    let exe = r.text("abC. |<>:\"/\\?*\u{1}é", 12);
    c.ask("profilename", &[&exe], rules::profile_file_name(&exe));

    let hz = r.decimal(-10, 600);
    c.ask("cap", &[&hz], rules::recommended_cap(hz));
    let target = r.int(0, 200) as i32;
    let mut watch = TargetWatch::default();
    let (mut now, mut fields) = (0, Fields::new());
    let mut args: Vec<Box<dyn std::fmt::Display>> = vec![Box::new(target)];
    for _ in 0..r.int(1, 14) {
        let fps = if r.chance(5) { 0.0 } else { f64::from(target) + r.decimal(-12, 12) };
        let step = r.int(300, 2000);
        now += step as u64;
        fields = fields.raw(watch.update(fps, target, now) as i32);
        args.push(Box::new(fps));
        args.push(Box::new(step));
    }
    c.ask("fit", &args.iter().map(AsRef::as_ref).collect::<Vec<_>>(), fields.0);
    let mut backup = String::new();
    for _ in 0..r.int(0, 4) {
        let had = r.int(0, 1);
        // Without a value of its own there is none to keep: the C++ version kept whatever the line said.
        let value = if had == 1 { r.int(0, 5_000_000_000) } else { 0 };
        let _ = writeln!(
            backup,
            "{}|{}|{}|{had}|{value}|{}",
            r.pick(&NAMES),
            r.pick(&["Base", "", "My game"]),
            r.int(0, 2),
            r.int(0, 1)
        );
    }
    if !backup.contains("|4") && !backup.contains("|5") {
        let written = DriverBackup::read(&backup).write();
        c.ask("backup", &[&backup], written.split_once('\n').unwrap().1);
    }
    let (current, recommended, step) = (r.int(0, 510), r.int(0, 300), r.int(-1, 1));
    let (mode, fps) = keys::step_cap(current as i32, recommended as i32, step as i32);
    c.ask("step", &[&current, &recommended, &step], Fields::new().raw(mode_number(mode)).raw(fps).0);
    let (fps, driver) = (r.int(0, 200), r.chance(2));
    for mode in [CapMode::Off, CapMode::Manual, CapMode::Recommended] {
        c.ask("captext", &[&mode_number(mode), &fps, &u8::from(driver)], keys::cap_text(mode, fps as i32, driver));
    }
}

fn overlay(c: &mut Cases, r: &mut Random) {
    let order = r.text("01234,", 11);
    c.ask("order", &[&order], osd::format_order(&osd::parse_order(&order)));
    let (moved, visible, top, since) = (r.chance(4), !r.chance(4), r.chance(2), r.int(0, 2000));
    c.ask(
        "raise",
        &[&u8::from(moved), &u8::from(visible), &u8::from(top), &since],
        u8::from(osd::needs_raise(moved, visible, top, since as u64)),
    );
    let (span, columns) = (r.int(0, 20), r.int(0, 12));
    let samples: Vec<_> =
        (0..r.int(0, 20)).map(|_| osd::GraphSample { age_seconds: r.decimal(-1, 21), ms: r.decimal(-1, 60) }).collect();
    let mut args: Vec<&dyn std::fmt::Display> = vec![&span, &columns];
    for s in &samples {
        args.push(&s.age_seconds);
        args.push(&s.ms);
    }
    let shown = osd::max_per_column(&samples, span as f64, columns as usize);
    c.ask("columns", &args, shown.iter().fold(Fields::new(), |f, v| f.number(v.unwrap_or(-1.0))).0);
    let (cap, median) = (r.int(-1, 300), r.decimal(-1, 40));
    c.ask("graphtop", &[&cap, &median], Fields::new().number(osd::graph_top_ms(cap as i32, median)).0);
    let device = r
        .some(
            &[
                "NVIDIA",
                "GeForce",
                "RTX",
                "4090",
                "AMD",
                "Ryzen",
                "7",
                "9",
                "9800X3D",
                "8-Core",
                "Processor",
                "Intel(R)",
                "Core(TM)",
                "i9-14900K",
                "CPU",
                "@",
                "3.20GHz",
                "14th",
                "Gen",
                "with",
                "Radeon",
                "Graphics",
                "Ultra",
                "Arc(TM)",
                "",
                "Xeon",
            ],
            7,
        )
        .join(" ");
    c.ask(
        "hardware",
        &[&device],
        Fields::new()
            .text(osd::short_gpu_name(&device))
            .text(osd::short_cpu_name(&device))
            .raw(osd::brand_color(&device).unwrap_or(0))
            .0,
    );
    let (title, model, shows_model, shows_type) = (r.int(0, 3), *r.pick(&["", "RTX 4090"]), r.chance(2), r.chance(2));
    c.ask(
        "hwtitle",
        &[&title, &"GPU", &model, &u8::from(shows_model), &u8::from(shows_type)],
        osd::HwTitle::ALL[title as usize].text("GPU", model, shows_model, shows_type),
    );
    let (base, accent, percent) = (r.int(0, 0xFF_FFFF), r.int(0, 0xFF_FFFF), r.int(-5, 110));
    c.ask("blend", &[&base, &accent, &percent], osd::blend(base as u32, accent as u32, percent as i32));
    let (interval, radius, time) = (r.int(0, 400), r.int(-1, 40), r.int(0, 2_000_000_000));
    let (x, y) = osd::orbit_offset(interval as i32, radius as i32, time as u64);
    c.ask("orbit", &[&interval, &radius, &time], Fields::new().raw(x).raw(y).0);
}

const SETTING_VALUES: [(&str, &[&str]); 72] = [
    ("corner", &["0", "3"]),
    ("overlayMargin", &["24"]),
    ("overlayItems", &["114695", "1", "0", "34359738367"]),
    ("overlayItemsVersion", &["4"]),
    ("compactOne", &["1"]),
    ("compactTwo", &["0"]),
    ("fpsLarge", &["0"]),
    ("fpsOnlyLarge", &["1"]),
    ("overlayOrder", &["0,1,2,3,4", "4,4,1"]),
    ("graphSpan", &["5", "20"]),
    ("overlayShown", &["0"]),
    ("overlayDesign", &["1"]),
    ("overlayTheme", &["5"]),
    ("classicTheme", &["6", "0"]),
    ("cardsOnly", &["1"]),
    ("hwTitle", &["2"]),
    ("brandColors", &["1"]),
    ("latencyShow", &["3"]),
    ("groupScale0", &["120"]),
    ("groupScale4", &["75"]),
    ("groupScale5", &["75"]),
    ("overlayRate", &["2"]),
    ("oledShift", &["0"]),
    ("latencyInput", &["1"]),
    ("theme", &["2"]),
    ("textSize", &["125", "200"]),
    ("closeToTray", &["0"]),
    ("powerYellowW", &["300"]),
    ("powerRedW", &["500"]),
    ("powerAlertW", &["0"]),
    ("powerSound", &["0"]),
    ("powerCapGuard", &["1"]),
    ("powerCapFps", &["30"]),
    ("powerCloseGuard", &["1"]),
    ("powerOverlayAlert", &["0"]),
    ("powerAlertDelay", &["15"]),
    ("powerCapDelay", &["15"]),
    ("powerCloseDelay", &["60"]),
    ("powerCountdown", &["0"]),
    ("trayReminderShown", &["1"]),
    ("knownRenderScalePercent", &["67"]),
    ("vrrMinHz", &["40"]),
    ("gsync0", &["1", "-1"]),
    ("gsync2", &["4"]),
    ("gsync4", &["0", "4"]),
    ("gsyncList", &["2"]),
    ("gsyncPending", &["1"]),
    ("gsyncChangedAt", &["134110000000000000"]),
    ("liveConsent", &["1"]),
    ("defaultEngine", &["1"]),
    ("antiCheatEngine", &["3"]),
    ("capNewGames", &["0"]),
    ("gpuCut", &["0"]),
    ("limiterDefaults", &["2"]),
    ("pacingPoint", &["1"]),
    ("overlayStyle0", &["18,55,1"]),
    ("overlayStyle3", &["8,100,0", "9"]),
    ("appX", &["-1200"]),
    ("appY", &["40"]),
    ("appW", &["434", "0"]),
    ("appH", &["500"]),
    ("hotkey", &["Ctrl+Shift+F", ""]),
    ("shortcutDefaults", &["2"]),
    ("reportHotkey", &["F9"]),
    ("notGameHotkey", &["F10"]),
    ("hintedGames", &["a.exe, b.exe"]),
    ("reportFolder", &["D:\\Reports", "\\\\server\\x"]),
    ("reportGameAction", &["2"]),
    ("reportLastChoice", &["1"]),
    ("alwaysGames", &["tool.exe"]),
    ("flickerApps", &["a.exe"]),
    ("exp.something", &["1"]),
];

/// Settings as the C++ version writes them: the keys that carry a version are always there and whole.
fn settings_file(c: &mut Cases, r: &mut Random) {
    let mut file = String::new();
    // Every file since 1.11 has the four styles, and the style in use.
    file.push_str("overlayStyle0=14,0,0\noverlayStyle1=14,0,0\noverlayStyle2=14,70,0\noverlayStyle3=14,70,0\n");
    for (key, values) in SETTING_VALUES {
        let version = ["overlayItemsVersion", "gsyncList", "limiterDefaults", "shortcutDefaults"].contains(&key);
        if !version && r.chance(3) {
            continue;
        }
        let whole = version || key == "overlayItems" || key == "gsyncChangedAt" || key.starts_with("overlayStyle");
        let value = if !whole && r.chance(6) { number_text(r) } else { (*r.pick(values)).to_owned() };
        let _ = writeln!(file, "{key}={value}");
    }
    let s = Settings::read(&file);
    c.ask("settings", &[&file], settings_fields(&s));
    assert_eq!(Settings::read(&s.write()), s, "{file}");
}

fn settings_fields(s: &Settings) -> String {
    let mut o = format!("{} {} {} ", s.corner as i32, s.margin, s.items);
    let n = i32::from;
    for (i, st) in s.styles.iter().enumerate() {
        let _ = write!(o, "{},{},{} ", st.pt, st.opacity_pct, n(st.two_columns));
        let _ = i;
    }
    let _ = write!(o, "{}{}{}{} ", n(s.compact_one), n(s.compact_two), n(s.fps_large), n(s.fps_only_large));
    let _ = write!(o, "{} ", osd::format_order(&s.order));
    for scale in s.group_scale {
        let _ = write!(o, "{scale} ");
    }
    let classic = s.classic_theme.map_or(0, |t| t as i32 + 1);
    let _ = write!(o, "{} {} {} {} {classic} ", s.graph_span, n(s.overlay_shown), s.design as i32, s.tile_theme as i32);
    let _ = write!(o, "{} {} {} {} ", n(s.cards_only), s.hw_title as i32, n(s.brand_colors), s.latency_rows);
    let _ = write!(o, "{} {} {} {} ", s.rate, n(s.oled_shift), n(s.latency_input), s.theme as i32);
    let p = &s.power;
    let _ = write!(o, "{} {} {} {} {} ", s.text_size, n(s.close_to_tray), p.yellow_w, p.red_w, p.alert_w);
    let _ = write!(o, "{}{} {} {} {} ", n(p.sound), n(p.overlay_alert), p.alert_delay, n(p.cap), p.cap_fps);
    let _ = write!(o, "{} {} {} {} ", p.cap_delay, n(p.close), p.close_delay, p.countdown);
    let _ = write!(o, "{} {} {} ", n(s.tray_reminder_shown), s.render_scale_pct, s.vrr_min_hz);
    if let Some(g) = &s.gsync {
        for choice in g.choice {
            let _ = write!(o, "{} ", choice.map_or(-1, |c| c as i32));
        }
        let _ = write!(o, "{} {} ", n(g.pending), g.changed_at);
    }
    let accepted = n(s.limiter_notice_accepted);
    let _ = write!(o, "{accepted} {} {} ", method_number(s.default_method), method_number(s.anti_cheat_method));
    let _ = write!(o, "{}{}{} ", n(s.cap_new_games), n(s.gpu_cut), n(s.pacing == Pacing::LowLatency));
    if let Some(w) = &s.window {
        let _ = write!(o, "{} {} {} {} ", w.x, w.y, w.w, w.h);
    }
    for text in [&s.overlay_key, &s.report_key, &s.not_a_game_key, &s.hinted_games, &s.report_folder] {
        let _ = write!(o, "[{text}] ");
    }
    for text in [&s.exclusions, &s.always_games, &s.flicker_apps, &s.flicker_hidden] {
        let _ = write!(o, "[{text}] ");
    }
    let _ = write!(o, "{} {} ", s.report_action as i32, s.report_last_choice as i32);
    let _ = write!(o, "{} {}", n(s.auto_update_check), s.last_update_check);
    o
}

fn gsync_model(c: &mut Cases, r: &mut Random) {
    let split = *r.pick(&[gsync::SPLIT_DEFAULT, gsync::SPLIT_LOWEST, 0x8002_0055, 0x8000_0032, 0]);
    let (fps, max, min) = (r.decimal(0, 200), r.decimal(40, 540), r.decimal(0, 90));
    let at = gsync::doubling(max, min, split);
    let fields = Fields::new().number(at.on_fps).number(at.off_fps).raw(gsync::multiplier_at(fps, max, min, split));
    let advice = gsync::cap_advice(fps, max, min, split).unwrap_or_default();
    c.ask("doubling", &[&fps, &max, &min, &split], fields.text(advice).text(gsync::fps_text(fps)).0);
    let (frame, current, low, high) = (r.decimal(0, 100), r.int(1, 5), r.decimal(0, 12), r.decimal(0, 30));
    c.ask("split", &[&frame, &current, &low, &high, &split], gsync::choose(frame, current as i32, low, high, split));
    let tweak = r.int(0, 4);
    let value = *r.pick(&[-1i64, 0, 3, 10, 25, 30, 50, 60, 1000, 3000, 0x8000_0055, 0x8001_0055]);
    let registry = u32::try_from(value).ok();
    let t = &gsync::TWEAKS[tweak as usize];
    let choice = t.choice_for(registry).map_or(-1, |i| i as i32);
    c.ask("choice", &[&tweak, &value], Fields::new().raw(choice).raw(t.effective(registry)).0);
}

fn latencies(c: &mut Cases, r: &mut Random) {
    let mut window = latency::Window::new(10_000_000);
    let mut sides = [latency::Accumulator::default(); 2];
    let mut time: i64 = 1_000_000_000;
    let mut args: Vec<Box<dyn std::fmt::Display>> = Vec::new();
    let mut choice = None;
    let (after, busy) = (r.decimal(0, 3), r.int(1, 6));
    for i in 0..r.int(1, 400) as usize {
        let step = match r.int(0, 80) {
            0 => -20_000_000,
            1 => 40_000_000,
            _ => r.int(50_000, 400_000),
        };
        time += step;
        let slower = if i % 2 == 1 { after } else { 0.0 };
        let frame = ((r.decimal(5, 9) + slower) * 1000.0).round() / 1000.0;
        let mut sample = latency::Sample::default();
        sample.qpc = time as u64;
        sample.frame_ms = frame.to_string().parse().unwrap();
        args.push(Box::new(step));
        args.push(Box::new(frame));
        for metric in Metric::ALL {
            let ms = if r.chance(busy) { ((r.decimal(-1, 40) + slower) * 1000.0).round() / 1000.0 } else { 0.0 };
            sample.set(metric, ms);
            if metric == Metric::Pc {
                sides[0].add_filter_gpu(ms);
            }
            args.push(Box::new(ms));
        }
        window.add(sample);
        sides[i % 2].add(&sample);
        choice = latency::osd_choice(&window.summary(), choice);
    }
    let [x, y] = sides.map(|side| side.summary());
    let mut o = Fields::new();
    for s in [window.summary(), x, y] {
        o = o.raw(s.frames).number(s.fps);
        for metric in Metric::ALL {
            o = o.raw(s.count(metric)).text(latency::ms_text(s.value(metric)));
        }
    }
    o = o.number(x.filter_gpu_ms).raw(choice.map_or(-1, |m| m as i32));
    o = o.text(latency::fairness_note(&x, &y).unwrap_or_default());
    for metric in Metric::ALL {
        let (before, after) = (x.value(metric), y.value(metric));
        let matters = latency::change_matters(before.unwrap_or(-1.0), after.unwrap_or(-1.0));
        o = o.text(latency::delta_text(before, after)).flag(matters);
    }
    c.ask("latency", &args.iter().map(AsRef::as_ref).collect::<Vec<_>>(), o.0);
}

/// Every name, tip and list, and the functions with few inputs.
fn tables(c: &mut Cases) {
    use osd::{Group, HwTitle, Item, Preset, RATES, Theme};
    c.ask("builtins", &[], games::built_in_list_text().replace(", flatline-rust", ""));
    let mut items: Vec<Item> = Group::ALL.iter().flat_map(|g| g.items()).copied().collect();
    items.sort_by_key(|item| *item as u8);
    let mut o = items.iter().fold(Fields::new(), |o, i| o.raw(*i as u8).text(i.name()).text(i.label()));
    for group in Group::ALL {
        o = o.text(group.name()).raw(group.all_box());
        o = group.items().iter().fold(o, |o, item| o.raw(*item as u8));
    }
    o = Preset::BUTTONS.iter().fold(o, |o, p| o.text(p.name()).raw(p.mask()));
    o = Theme::ALL.iter().fold(o, |o, t| o.text(t.name()).raw(t.accent()));
    o = RATES.iter().fold(o, |o, (name, ticks)| o.text(name).raw(ticks));
    c.ask("osditems", &[], HwTitle::ALL.iter().fold(o, |o, h| o.text(h.name())).0);
    let mut o = Fields::new();
    for t in &gsync::TWEAKS {
        o = o.text(t.value_name).raw(t.driver_default).text(t.label).text(t.tip);
        o = t.choices.iter().fold(o, |o, (label, value)| o.text(label).raw(value.map_or(-1, i64::from)));
        assert_eq!(text::end_sentences(t.tip), t.tip);
    }
    o = gsync::WATCHED.iter().fold(o, |o, (name, default, meaning)| o.text(name).raw(default).text(meaning));
    o = o.text(gsync::PRESENT_METHOD_TIP);
    o = (-1..4).fold(o, |o, v| o.text(gsync::present_method_status((v >= 0).then_some(v))));
    c.ask("tweaks", &[], o.0);
    let metrics = Metric::ALL.iter().fold(Fields::new(), |o, m| {
        o.text(m.name()).text(m.tip()).text(m.osd_label()).raw(m.min_samples()).flag(m.needs_input_tracking())
    });
    c.ask("metrics", &[], metrics.0);
    for bits in 0..8 {
        let on = |bit: i32| bits & bit != 0;
        let digits = [&(bits & 1) as &dyn std::fmt::Display, &((bits & 2) >> 1), &((bits & 4) >> 2)];
        c.ask("follows", &digits, u8::from(paths::task_follows_this_copy(on(1), on(2), on(4))));
        c.ask("loadask", &digits, anticheat::load_ask(on(1), on(2), on(4)) as i32);
    }
    for quality in -1..9 {
        c.ask("quality", &[&quality, &1], upscaler::quality_name(quality, true));
        c.ask("quality", &[&quality, &0], upscaler::quality_name(quality, false));
    }
    let presets = [-1, 0, 1, 11, 26, 27, 0xFF_FFFE, 0xFF_FFFF];
    for a in presets {
        for b in presets {
            for used in 0..8 {
                let part = |bit: i32, applied, forced, game| upscaler::PresetSource {
                    used: used & bit != 0,
                    applied,
                    forced,
                    game,
                };
                let parts = [part(1, a, b, 3), part(2, b, a, -1), part(4, -1, a, b)];
                let summary = upscaler::preset_summary(&parts[0], &parts[1], &parts[2]);
                let args: Vec<i32> =
                    parts.iter().flat_map(|p| [i32::from(p.used), p.applied, p.forced, p.game]).collect();
                let args: Vec<&dyn std::fmt::Display> = args.iter().map(|a| a as _).collect();
                c.ask("preset", &args, upscaler::detail(&["Quality", &summary, ""]));
            }
        }
    }
    for wrapper in ["", "ReShade"] {
        c.ask("wait", &[&wrapper], join::wait_text(wrapper));
        for state in 0..4 {
            c.ask("joined", &[&state, &wrapper], join::report_text(state, wrapper));
        }
    }
    for limiter in [false, true] {
        c.ask("pacingtext", &[&0, &u8::from(limiter)], keys::pacing_text(Pacing::Smooth, limiter));
        c.ask("pacingtext", &[&1, &u8::from(limiter)], keys::pacing_text(Pacing::LowLatency, limiter));
    }
    for version in
        ["10.0.26100.4652", "10.0.22000", "10.0.19045.1", "6.3.9600", "", "11", "10.0.x", "10.0", "10.0.22000.1.2"]
    {
        c.ask("windows", &[&version], feedback::windows_name(version));
        c.ask(
            "feedback",
            &[&version, &"Windows é (1)"],
            feedback::feedback_url("EeK9X/Flatline", &format!("{version} (Stable)"), "Windows é (1)"),
        );
    }
    for open in
        ["overview", "settings", "settings/limiter", "settings/", "hdr/limiter", "", "Settings", "settings/about/x"]
    {
        let answer = switches::parse_open(open)
            .map_or(String::new(), |(tab, s)| Fields::new().raw(tab).raw(s.map_or(-1, |s| s as i32)).0);
        c.ask("open", &[&open], answer);
    }
    for clock in ["0", "1766620800", "", "-1", "12a", "1234567890123", "999999999999"] {
        c.ask("clock", &[&clock], switches::parse_clock(clock).map_or(String::new(), |t| t.to_string()));
    }
}
