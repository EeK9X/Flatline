//! What this version's settings and per-game files promise on their own.

mod common;

use common::Random;
use flatline_core::osd::{Item, Preset};
use flatline_core::rules::{CapMode, DriverBackup, DriverValue, Highlights, Method, Rule, Rules, profile_file_name};
use flatline_core::settings::{GsyncSaved, Settings, ThemeMode, WindowPlace};
use flatline_core::{games, keys, osd, paths, text};

#[test]
fn a_new_user_starts_with_the_defaults() {
    let s = Settings::read("");
    assert_eq!(s, Settings::default());
    assert_eq!((s.theme, s.text_size, s.preset()), (ThemeMode::Dark, 100, Preset::Standard));
    assert!(!s.limiter_notice_accepted, "a new user hasn't seen the single-player notice");
    assert!(!Item::Cap.shown_in(s.items) && !Item::GpuPower.shown_in(s.items));
    assert_eq!((s.style().opacity_pct, s.style().pt), (0, 14));
}

#[test]
fn everything_survives_a_save() {
    let mut s = Settings {
        items: Preset::Detailed.mask() | Item::Cap.bit(),
        classic_theme: Some(osd::Theme::Ice),
        gsync: Some(GsyncSaved {
            choice: [Some(1), None, Some(0), Some(2), Some(4)],
            pending: true,
            changed_at: u64::MAX,
        }),
        window: Some(WindowPlace { x: -1500, y: 12, w: 434, h: 500 }),
        report_folder: "D:\\Capturas de tela\\日本語".into(),
        default_method: Method::Driver,
        anti_cheat_method: Method::Game,
        last_update_check: 1_766_620_800,
        ..Settings::default()
    };
    s.style_mut().two_columns = true;
    *s.fps_large_mut() = false;
    assert!(s.styles[Preset::Custom as usize].two_columns);
    assert_eq!(Settings::read(&s.write()), s);
}

#[test]
fn lists_fit_on_one_line() {
    let s = Settings { exclusions: "one.exe\r\ntwo.exe\n three.exe;four.exe".into(), ..Settings::default() };
    assert_eq!(Settings::read(&s.write()).exclusions, "one.exe, two.exe, three.exe, four.exe");
}

#[test]
fn text_with_a_line_break_cannot_add_a_setting() {
    let s = Settings { report_folder: "C:\\x\ncorner=0".into(), ..Settings::default() };
    let read = Settings::read(&s.write());
    assert_eq!(read.corner, s.corner);
}

#[test]
fn lines_this_version_does_not_know_stay() {
    let text = "exp.something=1, 2\nmotionLastMode=4\ncorner=1\nexp.something=3\n";
    let s = Settings::read(text);
    assert_eq!(s.other, [("exp.something".into(), "3".into()), ("motionlastmode".into(), "4".into())]);
    assert_eq!(Settings::read(&s.write()).other, s.other);
    let flood: String = (0..10_000).map(|i| format!("key{i}=x\n")).collect();
    assert!(Settings::read(&flood).other.len() <= 200);
}

#[test]
fn lists_numbered_another_way_start_over() {
    let s = Settings::read("overlayItems=1\noverlayItemsVersion=1\ngsync4=1\n");
    assert_eq!((s.items, s.gsync), (Preset::Standard.mask(), None));
}

#[test]
fn settings_from_elsewhere_open_no_other_computer() {
    let share = "reportFolder=\\\\server\\share\nexp.overlayblock.files=\\\\server\\x.dll\ncorner=0\n";
    let (s, left_out) = Settings::read_from_elsewhere(share, "D:\\Reports");
    assert!(left_out && s.report_folder.is_empty() && s.other.is_empty());
    assert_eq!(s.corner, Settings::read(share).corner);
    let (s, left_out) = Settings::read_from_elsewhere(share, "//SERVER/share/");
    assert!(!left_out && !s.report_folder.is_empty(), "the folder in use already stays");
    assert!(!Settings::read_from_elsewhere("reportFolder=E:\\Flatline\n", "").1);
}

#[test]
fn broken_files_never_stop_the_app() {
    let mut r = Random::new();
    let good = Settings::default().write();
    let profile = Rule { hdr_fix: true, load_told: true, ..Rule::default() }.write("game.exe");
    for _ in 0..5000 {
        let (mut a, mut b) = (good.clone(), profile.clone());
        for _ in 0..r.int(1, 8) {
            (a, b) = (r.damage(&a), r.damage(&b));
        }
        // The first save tidies up; from then on nothing moves.
        let s = Settings::read(&Settings::read(&a).write());
        assert_eq!(Settings::read(&s.write()), s);
        if let Some((exe, rule)) = Rule::read(&b) {
            assert_eq!(Rule::read(&rule.write(&exe)), Some((exe, rule)));
        }
        let noise = r.text("=\n\r|#,;0123456789-+ .:\\/exeEXE\u{0}\u{1f}é😀", 200);
        Settings::read(&noise);
        Rule::read(&noise);
        DriverBackup::read(&noise);
        text::parse_dimensions(&noise);
        paths::task_command(&noise);
    }
}

#[test]
fn a_games_file_keeps_its_choices() {
    let rule = Rule {
        mode: CapMode::Manual,
        fps: 117,
        method: Method::Flatline,
        sdr_hdr: true,
        sdr_hdr_highlights: Highlights::BrightColors,
        load_told: true,
        other: vec![("motion".into(), "crt-beam".into())],
        ..Rule::default()
    };
    assert_eq!(Rule::read(&rule.write("Game.exe")), Some(("Game.exe".into(), rule.clone())));
    assert!(Rule::read("mode=manual\n").is_none(), "no game named");
    let mut rules = Rules::default();
    rules.set("GAME.exe", rule.clone());
    assert_eq!(rules.get("game.EXE"), Some(&rule));
    assert_eq!(profile_file_name("My|Game?.exe"), "mygame_.exe.ini");
}

#[test]
fn flatline_anyway_covers_the_limiter_only() {
    let mut rule = Rule { hdr_fix: true, sdr_hdr: true, ..Rule::default() };
    rule.allow_limiter_despite_anti_cheat();
    assert!(rule.anti_cheat_override && !rule.loads_features());
}

#[test]
fn the_undo_file_keeps_each_profile_value() {
    let mut backup = DriverBackup::default();
    let value =
        DriverValue { profile: "Base|\nProfile".into(), created: false, before: Some(0x8000_0055), predefined: true };
    backup.set("Game.exe", value);
    backup.set("new.exe", DriverValue { profile: "New".into(), created: true, ..DriverValue::default() });
    let read = DriverBackup::read(&backup.write());
    assert_eq!(read, backup);
    assert_eq!(read.get("game.exe").map(|v| (v.profile.as_str(), v.before)), Some(("BaseProfile", Some(0x8000_0055))));
    assert_eq!(read.get("new.exe").and_then(|v| v.before), None);
}

#[test]
fn neither_flatline_is_a_game() {
    for exe in ["Flatline.exe", "C:\\Apps\\Flatline-Rust.exe"] {
        assert!(games::classify(exe, "", &[], &[]).is_blocked(), "{exe}");
    }
}

#[test]
fn shortcuts_differ() {
    let all =
        [keys::OVERLAY, keys::REPORT, keys::NOT_A_GAME, keys::CAP_UP, keys::CAP_DOWN, keys::CAP_TOGGLE, keys::PACING];
    for (i, a) in all.iter().enumerate() {
        assert!(!all[i + 1..].iter().any(|b| keys::same_keys(a, b)), "{a}");
    }
    assert!(keys::same_keys("ctrl + alt+D", "Ctrl+Alt+D"));
}

#[test]
fn one_file_holds_the_settings_and_every_game() {
    use flatline_core::file;
    let mut s = Settings { margin: 30, cap_up_key: String::new(), driver_pacing: true, ..Settings::default() };
    s.exclusions = "a.exe\nb.exe".into();
    let mut rules = Rules::default();
    let rule = Rule { mode: CapMode::Manual, fps: 97, other: vec![("motion".into(), "x".into())], ..Rule::default() };
    rules.set("игра [demo].EXE", rule.clone());
    rules.set("b.exe", Rule::default());
    let text = file::write(&s, &rules);
    assert!(file::is_ours(&text));
    let (back, games) = file::read(&text);
    assert_eq!((back.margin, back.cap_up_key.as_str(), back.driver_pacing), (30, "", true));
    assert_eq!(back.exclusions, "a.exe, b.exe");
    assert_eq!(games.get("игра [demo].exe"), Some(&rule));
    assert_eq!(games.iter().count(), 2);
    assert_eq!(file::write(&back, &games), text);
    assert_eq!(file::read(&text.replace('\n', "\r\n")).1.iter().count(), 2);
}

#[test]
fn a_damaged_file_never_stops_the_start() {
    use flatline_core::file;
    let mut rules = Rules::default();
    rules.set("game.exe", Rule { mode: CapMode::Manual, ..Rule::default() });
    let text = file::write(&Settings::default(), &rules);
    for end in (0..text.len()).step_by(7) {
        file::read(&text[..end]);
    }
    for text in ["", "[", "[]", "[]\n[", "\n[\n", "a=b", "[x\nmode=manual", "\u{0}[\u{0}"] {
        assert!(!file::is_ours(text));
        file::read(text);
    }
}
