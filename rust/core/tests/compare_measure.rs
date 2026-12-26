//! Like compare.rs, for what Flatline measures and says about a game: frames, frame generation, the way to the screen,
//! overlays, other cards and HDR. FLATLINE_OLD_MEASURE names the C++ side's program, which `../compare/build.sh` builds.

mod common;

use common::{Cases, Fields, Random, joined};
use flatline_core::frame_gen::{Event, EventKind, History, Meter, Rates, Summary};
use flatline_core::frames::{Analyzer, FlickerRisk, Frame, Stats};
use flatline_core::overlays::{self, Overlay};
use flatline_core::rules::Rule;
use flatline_core::*;
use std::fmt::Write as _;

#[test]
fn measurements_match_the_cpp_version() {
    let Ok(old) = std::env::var("FLATLINE_OLD_MEASURE") else {
        println!("FLATLINE_OLD_MEASURE isn't set: nothing compared.");
        return;
    };
    let mut cases = Cases::default();
    let mut r = Random::new();
    for _ in 0..400 {
        frame_times(&mut cases, &mut r);
        present_mon(&mut cases, &mut r);
        generated_frames(&mut cases, &mut r);
        readings(&mut cases, &mut r);
    }
    for _ in 0..3000 {
        presentation(&mut cases, &mut r);
        other_programs(&mut cases, &mut r);
        cards(&mut cases, &mut r);
        hdr_facts(&mut cases, &mut r);
        hdr_mods(&mut cases, &mut r);
        presets(&mut cases, &mut r);
        small(&mut cases, &mut r);
    }
    files(&mut cases);

    cases.compare(&old);
}

const TICKS: u64 = 10_000_000;

fn list<T>(items: &[T], text: impl Fn(&T) -> String) -> String {
    items.iter().map(text).collect::<Vec<_>>().join("\u{1f}")
}

fn frame_list(frames: &[Frame]) -> String {
    list(frames, |f| format!("{},{},{},{},{}", f.qpc, f.swap_chain, f.present_ms, f.display_ms, f.until_displayed_ms))
}

/// A session as games make them: a steady rate, jitter, alternating times, slow parts, hitches, pauses, dropped frames,
/// a second swap chain whose frames arrive late, and now and then a jump of the clock.
fn session(r: &mut Random, count: i64) -> Vec<Frame> {
    let mut frames = Vec::new();
    let mut now = r.int(1, 1_000_000_000_000) as u64;
    let main = *r.pick(&[0x1F0u64, 7, 0, u64::MAX]);
    let mut base = 7.0;
    let mut style = 0;
    for i in 0..count {
        if i == 0 || r.chance(80) {
            base = r.decimal(2, 40);
            style = r.int(0, 4);
        }
        let mut ms = match style {
            0 => base,
            1 => base * r.decimal(9, 11) / 10.0,
            2 if i % 2 == 0 => base * 1.7,
            3 => base * (1.0 + (i as f64 / 15.0).sin() * 0.4),
            4 => r.decimal(0, 150),
            _ => base,
        };
        match r.int(0, 300) {
            0 => ms = r.decimal(1990, 9000),
            1 => ms = *r.pick(&[2000.0, 1999.9999, 104.8575, 104.8576, 0.0001]),
            2..6 => ms *= r.decimal(2, 12),
            _ => {}
        }
        // Windows' clock has steps of 100 ns.
        let steps = |ms: f64| ((ms * 1e4).round() / 1e4) as f32;
        now += (ms * 1e4) as u64;
        let display = if r.chance(10) { ms * r.decimal(5, 15) / 10.0 } else { ms };
        let shown = !r.chance(25);
        let mut frame = Frame {
            qpc: now,
            swap_chain: main,
            present_ms: if r.chance(60) { 0.0 } else { steps(ms) },
            display_ms: if shown && !r.chance(60) { steps(display) } else { 0.0 },
            until_displayed_ms: if shown { steps(ms * 1.3 + 0.1) } else { 0.0 },
            flags: 0,
        };
        frames.push(frame);
        if style == 1 && r.chance(3) {
            frame.swap_chain = *r.pick(&[9, 7, 0x2000]);
            frame.qpc -= (r.int(0, 3_000_000) as u64).min(frame.qpc - 1);
            frames.push(frame);
        }
        if r.chance(400) {
            now += r.int(0, 100_000_000_000) as u64;
        }
    }
    frames
}

fn summary(mut f: Fields, s: &Summary) -> Fields {
    let rates = s.rates.unwrap_or(Rates { real_fps: 0.0, shown_fps: 0.0 });
    f = f.raw(s.samples).flag(s.found).flag(s.rates.is_some());
    f.number(s.generating_pct).number(rates.real_fps).number(rates.shown_fps).text(s.text())
}

fn stats(f: Fields, s: &Stats) -> Fields {
    f.raw(s.swap_chain)
        .raw(s.frames)
        .raw(s.dropped)
        .number(s.seconds)
        .raw(s.present_intervals)
        .number(s.avg_ms)
        .number(s.avg_fps)
        .number(s.p50_ms)
        .number(s.p99_ms)
        .number(s.max_ms)
        .number(s.low1_fps)
        .number(s.low01_fps)
        .raw(s.display_intervals)
        .number(s.avg_display_hz)
        .number(s.median_display_ms)
        .number(s.p99_display_ms)
        .number(s.display_jitter_ms)
        .raw(s.rated)
        .number(s.flatness_pct)
        .raw(s.spikes)
        .raw(s.swings)
        .raw(s.lfc_crossings)
        .raw(s.uneven_episodes)
        .number(s.lfc_time_pct)
        .number(s.low_rate_time_pct)
        .raw(s.flicker_score)
        .text(s.flicker_risk.map_or("UNKNOWN", FlickerRisk::name))
        .raw(s.pauses)
        .number(s.pause_seconds)
}

/// Readings as "qpc,tools,real,shown", with empty rates where they are unknown.
fn history(r: &mut Random, start: u64, count: i64) -> (History, String) {
    let mut history = History::default();
    let mut text = Vec::new();
    let mut now = start;
    let mut on = false;
    for _ in 0..count {
        now = (now + if r.chance(6) { 0 } else { TICKS }).saturating_sub(if r.chance(20) { 5000 } else { 0 });
        on ^= r.chance(5);
        // Fractions of a power of two: their sum doesn't depend on the order.
        let real = r.int(160, 720) as f64 / 8.0;
        let shown = if on { real * *r.pick(&[1.5, 2.0, 3.0, 4.0, 2.09375, 1.00390625]) } else { real };
        let tools = if r.chance(4) { 0 } else { r.int(0, 127) as u32 };
        let rates = (!r.chance(4)).then_some(Rates { real_fps: real, shown_fps: shown });
        history.add(now, rates, tools);
        text.push(match rates {
            Some(rates) => format!("{now},{tools},{},{}", rates.real_fps, rates.shown_fps),
            None => format!("{now},{tools},,"),
        });
    }
    (history, text.join("\u{1f}"))
}

fn frame_times(cases: &mut Cases, r: &mut Random) {
    let count = *r.pick(&[0, 1, 5, 30, 200, 900]);
    let frames = session(r, count);
    let min_hz = *r.pick(&[48.0, 40.0, 0.0, 60.0]);
    let max_hz = *r.pick(&[0.0, 144.0, 120.0, 240.0, 30.0]);
    let split = *r.pick(&[gsync::SPLIT_DEFAULT, gsync::SPLIT_LOWEST, 0x8000_0000]);
    let most = *r.pick(&[4_000_000usize, 4_000_000, 700, 100, 7, 1]);
    let start = frames.first().map_or(1, |f| f.qpc.saturating_sub(TICKS));
    let count = r.int(0, 30);
    let (history, history_text) = history(r, start, count);
    let name = *r.pick(&["game.exe", "a, \"b\".exe", "ff7remake_.exe"]);
    let seconds = r.decimal(0, 5);

    let mut analyzer = Analyzer::new(TICKS, min_hz);
    analyzer.set_doubling(max_hz, split);
    analyzer.max_frames = most;
    frames.iter().for_each(|frame| analyzer.add(*frame));

    let mut csv = Vec::new();
    frames::write_csv(&mut csv, &analyzer, name, 42, &history).unwrap();
    let mut f = Fields::new().flag(analyzer.truncated()).raw(analyzer.frames().len());
    f = f.text(String::from_utf8(csv).unwrap());
    for seconds in [0.5, 10.0, seconds] {
        let recent = analyzer.recent_stats(seconds);
        f = stats(f, &recent).raw(analyzer.recent_frames(seconds).count());
        f = f.text(recent.report("Last seconds", &history.recent(seconds, TICKS)));
    }
    if !analyzer.truncated() {
        let all = analyzer.stats();
        let generated = history.summary();
        f = stats(f, &all).number(analyzer.session_seconds()).text(all.report("Whole session", &generated));
        for (label, value) in all.rows(&generated) {
            f = f.text(label).text(value);
        }
        f = f.text(frames::SESSION_LOG_HEADER);
        f = f.text(frames::session_log_row("2026-11-05 21:14:03", name, 42, false, &all, &generated));
    }
    let args: [&dyn std::fmt::Display; 9] =
        [&TICKS, &min_hz, &max_hz, &split, &most, &frame_list(&frames), &history_text, &name, &seconds];
    cases.ask("frames", &args, f.0);
}

fn present_mon(cases: &mut Cases, r: &mut Random) {
    // A recording's file, with plain numbers.
    let columns = ["SwapChainAddress", "MsBetweenPresents", "MsBetweenDisplayChange", "MsUntilDisplayed"];
    let mut header = vec!["Application", "ProcessID"];
    header.push(*r.pick(&["TimeInQPC", "CPUStartQPC", "timeinqpc", "CPUStartTime"]));
    header.extend(columns.iter().filter(|_| !r.chance(40)));
    let mut csv = String::from(if r.chance(4) { "\u{feff}" } else { "" });
    let end = if r.chance(2) { "\r\n" } else { "\n" };
    csv += &header.join(",");
    csv += end;
    for _ in 0..r.int(0, 12) {
        let mut row = vec![
            r.pick(&["game.exe", "\"a, b.exe\"", ""]).to_string(),
            "42".into(),
            r.pick(&["123456789", "0", "18446744073709551615", "5"]).to_string(),
            r.pick(&["0x1F2E3D", "0xffffffffffffffff", "99", "0"]).to_string(),
        ];
        for _ in 0..3 {
            row.push(r.pick(&["7.2539", "NA", "", "0", "0.0000", "-1.5", "1e1", "16.6667", "\"8.5\""]).to_string());
        }
        row.truncate(if r.chance(15) { r.int(0, 7) as usize } else { 7 });
        csv += &row.join(",");
        csv += end;
        if r.chance(9) {
            csv += end;
        }
    }
    let answer = match frames::read_present_mon(&csv) {
        Err(error) => Fields::new().text(error),
        Ok(frames) => frames.iter().fold(Fields::new(), |f, frame| {
            let ms = [frame.present_ms, frame.display_ms, frame.until_displayed_ms];
            ms.iter().fold(f.raw(frame.qpc).raw(frame.swap_chain), |f, ms| f.number(f64::from(*ms)))
        }),
    };
    if !csv.is_empty() {
        cases.ask("csv", &[&csv], answer.0);
    }

    // The same run measured twice, on real swap chains: address 0 stands for none.
    let count = r.int(0, 200);
    let mut ours = session(r, count);
    ours.retain(|frame| frame.swap_chain != 0);
    let from = r.int(0, ours.len() as i64) as usize;
    let to = r.int(from as i64, ours.len() as i64) as usize;
    let mut theirs = ours[from..to].to_vec();
    match r.int(0, 5) {
        0 => {
            let factor = *r.pick(&[1.01, 1.004, 1.018, 0.997, 0.9]);
            theirs.iter_mut().for_each(|frame| frame.present_ms *= factor);
        }
        5 => theirs.iter_mut().for_each(|frame| frame.display_ms *= 1.004),
        1 => theirs.iter_mut().for_each(|frame| frame.swap_chain ^= 1 << r.int(0, 1)),
        2 => {
            let few = *r.pick(&[50, 100, 150]);
            theirs.retain(|_| !r.chance(few));
        }
        _ => {}
    }
    theirs.retain(|frame| frame.swap_chain != 0);
    let mut analyzer = Analyzer::new(TICKS, 48.0);
    ours.iter().for_each(|frame| analyzer.add(*frame));
    let (matches, report) = frames::compare_with_present_mon(&analyzer, &theirs);
    let args: [&dyn std::fmt::Display; 4] = [&TICKS, &48.0, &frame_list(&ours), &frame_list(&theirs)];
    cases.ask("check", &args, Fields::new().flag(matches).text(report).0);
}

fn generated_frames(cases: &mut Cases, r: &mut Random) {
    use EventKind::*;
    let kinds = [MarkerSimulation, MarkerRender, MarkerPresent, TypedPresent, DriverFrame, OtherPresent];
    let frequency = *r.pick(&[TICKS, 1_000_000, 24_000_000]);
    let tools = if r.chance(5) { 0 } else { 1 << r.int(0, 6) | if r.chance(3) { 1 << r.int(0, 6) } else { 0 } };
    let mut meter = Meter::new(frequency);
    let mut events: Vec<(u64, u64, u8)> = Vec::new();
    let start = r.int(1, 1_000_000_000) as u64;
    let end = start + frequency * r.int(0, 40) as u64 / 10;
    let mut stream = |r: &mut Random, fps: f64, kind: u8, value: &dyn Fn(u64) -> u64| {
        let step = frequency as f64 / fps;
        let stop = if r.chance(6) { end - (end - start) / r.int(2, 9) as u64 } else { end };
        for i in 0.. {
            let qpc = start + (i as f64 * step) as u64;
            if qpc > stop {
                break;
            }
            events.push((qpc + r.int(0, step as i64 / 4) as u64, value(i), kind));
        }
    };
    let real = r.decimal(10, 90);
    let times = *r.pick(&[1.0, 1.05, 1.3, 1.6, 2.0, 3.0, 4.0, 6.0, 9.0]);
    stream(r, real * times, 6, &|_| 1);
    if r.chance(4) {
        stream(r, real / 3.0, 6, &|_| 2);
    }
    for kind in 0..3 {
        if r.chance(3) {
            let repeat = r.int(1, 2) as u64;
            stream(r, real * repeat as f64, kind, &|i| i / repeat);
        }
    }
    if r.chance(3) {
        let generated = *r.pick(&[50, 101, 150, 777]);
        let each = r.int(1, 4) as u64;
        stream(r, real * times, 3, &|i| if i % (each + 1) == 0 { i % 3 } else { generated });
    }
    if r.chance(4) {
        let kind = *r.pick(&[100, 100, 101]);
        stream(r, real, 4, &|_| kind);
    }
    if r.chance(3) {
        stream(r, real * 2.5, 5, &|_| 3);
    }
    events.sort_by_key(|(qpc, ..)| *qpc);
    for (qpc, value, kind) in &events {
        match kinds.get(usize::from(*kind)) {
            Some(kind) => meter.add_event(Event { qpc: *qpc, value: *value, kind: *kind }),
            None => meter.add_present(*qpc, *value),
        }
    }
    let rates = meter.rates(tools);
    let mut f = Fields::new().raw(meter.newest_present().unwrap_or(0)).flag(rates.is_some());
    let shown = rates.unwrap_or(Rates { real_fps: 0.0, shown_fps: 0.0 });
    f = f.number(shown.real_fps).number(shown.shown_fps).number(shown.generated_fps());
    f = f.text(rates.map(|rates| rates.generated_text()).unwrap_or_default());
    let events = list(&events, |(qpc, value, kind)| format!("{qpc},{value},{kind}"));
    cases.ask("rates", &[&frequency, &tools, &events], f.0);
}

fn readings(cases: &mut Cases, r: &mut Random) {
    let start = r.int(0, 100_000_000) as u64;
    let count = *r.pick(&[0, 1, 3, 10, 60, 250]);
    let (history, text) = history(r, start, count);
    let seconds = *r.pick(&[0.0, 1.0, 10.0, 25.5, 1000.0]);
    let times: Vec<u64> = (0..5).map(|_| start + r.int(0, count.max(1) * 12_000_000) as u64).collect();
    let mut f = summary(summary(Fields::new(), &history.summary()), &history.recent(seconds, TICKS));
    for qpc in &times {
        f = f.raw(history.at(*qpc, TICKS).map_or(0, |sample| sample.qpc));
    }
    cases.ask("readings", &[&TICKS, &text, &seconds, &list(&times, u64::to_string)], f.0);
}

const MODELS: [&str; 11] = [
    "",
    "Hardware: Legacy Flip",
    "Hardware: Legacy Copy to front buffer",
    "Hardware: Independent Flip",
    "Composed: Flip",
    "Composed: Copy with GPU GDI",
    "Composed: Copy with CPU GDI",
    "Hardware Composed: Independent Flip",
    "Composed Flip",
    "Other",
    "HARDWARE: LEGACY FLIP",
];
const DLLS: [&str; 34] = [
    "d3d8.dll",
    "ddraw.dll",
    "d3d9.dll",
    "d3d10.dll",
    "d3d10_1.dll",
    "d3d10core.dll",
    "D3D11.dll",
    "d3d11.dll",
    "d3d12.dll",
    "D3D12Core.dll",
    "dxgi.dll",
    "vulkan-1.dll",
    "opengl32.dll",
    "nvoglv64.dll",
    "amdvlk64.dll",
    "igvk64.dll",
    "vulkan_lvp.dll",
    "atio6axx.dll",
    "atioglxx.dll",
    "amdogl.dll",
    "ig9icd64.dll",
    "igxelpicd64.dll",
    "kernel32.dll",
    "nvngx_dlssg.dll",
    "sl.dlss_g.dll",
    "libxess_fg.dll",
    "nvpresent64.dll",
    "amd_fidelityfx_dx12.dll",
    "amd_fidelityfx_framegeneration_dx12.dll",
    "ffx_frameinterpolation_x64.dll",
    "ffx_fsr2_x64.dll",
    "",
    "nvngx_dlss.dll",
    "winmm.dll",
];
const FOLDERS: [&str; 9] = [
    "",
    "C:\\Windows\\System32\\",
    "c:\\WINDOWS\\SysWOW64\\",
    "D:\\Games\\X\\",
    "D:/Games/X/",
    "E:\\Windows\\System32\\",
    "C:\\Windows\\System32\\DriverStore\\FileRepository\\nv_1\\",
    "C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssg\\versions\\1\\files\\",
    "D:\\ubisoft game launcher\\",
];

fn modules(r: &mut Random) -> Vec<String> {
    let folder = *r.pick(&FOLDERS);
    let few = r.chance(2);
    let one = |r: &mut Random| {
        let folder = if r.chance(2) { folder } else { *r.pick(&FOLDERS) };
        let common = ["vulkan-1.dll", "opengl32.dll", "atio6axx.dll", "nvoglv64.dll", "d3d9.dll"];
        format!("{folder}{}", if few { r.pick(&common) } else { r.pick(&DLLS) })
    };
    (0..r.int(0, 7)).map(|_| one(r)).collect()
}

fn presentation(cases: &mut Cases, r: &mut Random) {
    let model = *r.pick(&MODELS);
    let (game, exclusive) = (!r.chance(8), r.chance(2));
    let mpo = r.int(-1, 1);
    let value = |r: &mut Random| r.pick(&[None, Some(0), Some(1), Some(5), Some(u32::MAX)]).to_owned();
    let (overlays, test_mode) = (value(r), value(r));
    let runtime = *r.pick(&["", "DXGI", "Direct3D 9", "Other"]);
    let info = presentation::Info {
        game,
        model,
        exclusive,
        mpo: (mpo >= 0).then_some(mpo == 1),
        mpo_off: presentation::mpo_off_setting(overlays, test_mode),
        runtime,
        collector: "ETW",
    };
    let f = Fields::new()
        .text(presentation::grade_name(presentation::grade(model, exclusive)))
        .text(presentation::model_display(model, exclusive))
        .text(info.heading())
        .text(info.summary())
        .text(info.path_text())
        .text(presentation::mpo_policy_text(info.mpo_off, mpo == 1));
    let number = |value: Option<u32>| value.map(|value| value.to_string()).unwrap_or_default();
    let (overlays, test_mode) = (number(overlays), number(test_mode));
    let args: [&dyn std::fmt::Display; 8] =
        [&u8::from(game), &model, &u8::from(exclusive), &mpo, &overlays, &test_mode, &runtime, &"ETW"];
    cases.ask("path", &args, f.0);

    let modules = modules(r);
    let paths: Vec<&str> = modules.iter().map(String::as_str).collect();
    let runtime = *r.pick(&["", "DXGI", "dxgi", "Direct3D 9", "D3D9", "Other"]);
    let api = *r.pick(&[0, 0, 0, 9, 10, 11, 12, 20, 30, 77]);
    let windows = *r.pick(&["", "C:\\Windows", "c:\\windows", "E:\\Windows"]);
    let answer = presentation::graphics_api(&paths, runtime, api, windows);
    cases.ask("api", &[&joined(&paths), &runtime, &api, &windows], answer);
    cases.ask("tools", &[&joined(&paths)], frame_gen::tools_from_modules(&paths));

    let (present, percent) = (r.int(-10, 16_384) as i32, r.int(0, 400) as i32);
    cases.ask("scale", &[&present, &percent], presentation::scaled_dimension(present, percent));
}

const OVERLAYS: [Overlay; 29] = [
    Overlay::Rtss,
    Overlay::Afterburner,
    Overlay::SpecialK,
    Overlay::LosslessScaling,
    Overlay::Steam,
    Overlay::Discord,
    Overlay::Nvidia,
    Overlay::GameBar,
    Overlay::Obs,
    Overlay::Reshade,
    Overlay::OptiScaler,
    Overlay::Overwolf,
    Overlay::Medal,
    Overlay::WallpaperEngine,
    Overlay::Nahimic,
    Overlay::Epic,
    Overlay::Ea,
    Overlay::Ubisoft,
    Overlay::Gog,
    Overlay::NvidiaCapture,
    Overlay::Amd,
    Overlay::Fossilize,
    Overlay::FaultTolerantHeap,
    Overlay::GameModeList,
    Overlay::SensorApps,
    Overlay::OledTextFix,
    Overlay::PureType,
    Overlay::MacType,
    Overlay::Phosphor,
];

fn other_programs(cases: &mut Cases, r: &mut Random) {
    let most = r.int(0, 14);
    let mut some = || (0..r.int(0, most)).map(|_| *r.pick(&OVERLAYS)).collect::<std::collections::BTreeSet<_>>();
    let ids = |set: &std::collections::BTreeSet<Overlay>| list(&Vec::from_iter(set), |o| (**o as i32).to_string());
    let (processes, modules, windows) = (some(), some(), some());
    let sensor_apps = r.some(&["iCUE", "Armoury Crate", "SignalRGB", "MSI Center"], 3);
    let limit = *r.pick(&[-1, 0, 60, 141]);
    let listed = r.int(-1, 1);
    let phosphor = r.int(-1, 1);
    let gpu_ms = *r.pick(&[-1.0, 0.0, 0.42, 9.996, 10.04, 123.456]);
    let state = overlays::State {
        modules_readable: r.chance(2),
        composed: r.chance(2),
        rtss_limit: (limit >= 0).then_some(limit),
        fossilize_every_frame: r.chance(4),
        fth_active: r.chance(4),
        game_mode_listed: (listed >= 0).then_some(listed == 1),
        phosphor: (phosphor >= 0).then_some((phosphor == 1, gpu_ms)),
        sensor_apps: sensor_apps.iter().copied().collect(),
        processes,
        modules,
        windows,
    };
    let findings = overlays::assess(&state);
    let mut f = Fields::new();
    for finding in &findings {
        f = f.raw(finding.overlay as i32).raw(finding.kind as i32).text(&finding.summary).text(&finding.steps);
        f = f.flag(finding.closable);
    }
    f = f.text(overlays::conflict_names(&findings));
    f = f.text(overlays::report_text(&findings, state.modules_readable));
    let args: [&dyn std::fmt::Display; 12] = [
        &ids(&state.processes),
        &ids(&state.modules),
        &ids(&state.windows),
        &joined(&sensor_apps),
        &u8::from(state.modules_readable),
        &u8::from(state.composed),
        &limit,
        &u8::from(state.fossilize_every_frame),
        &u8::from(state.fth_active),
        &listed,
        &phosphor,
        &gpu_ms,
    ];
    cases.ask("assess", &args, f.0);
}

/// Every file name the modules know, in every folder and with every product.
fn files(cases: &mut Cases) {
    let source = concat!(include_str!("../src/overlays.rs"), include_str!("../src/hdr.rs"));
    let known = source.split('"').filter(|text| text.ends_with(".exe") || text.ends_with(".dll"));
    let more = [
        "renodx-game.addon64",
        "luma-x.addon",
        "autohdr.addon32",
        "other.addon64",
        "renodx.dll",
        "nvngx_x.dll",
        "libxess.dll",
        "amd_fidelityfx_vk.dll",
        "ffx_x.dll",
        "sl.interposer.dll",
        "nvpresent64.dll",
        "game.exe",
        "",
    ];
    // All but one common name.
    for file in known.chain(more).filter(|file| *file != "overlay.dll") {
        for folder in FOLDERS {
            let folder = folder.to_ascii_lowercase();
            for product in ["", "reshade", "special k", "optiscaler 0.7", "dxvk", "microsoft"] {
                let name = |overlay: Option<Overlay>| overlay.map_or("-", Overlay::name);
                let f = Fields::new()
                    .text(name(overlays::from_process(file)))
                    .text(name(overlays::from_window_process(file)))
                    .text(name(overlays::from_module(&format!("{folder}{file}"), product)))
                    .text(overlays::sensor_app(file).unwrap_or("-"))
                    .flag(overlays::is_proxy(file))
                    .flag(overlays::is_watched(file))
                    .flag(overlays::is_phosphor(file))
                    .flag(hdr::is_reshade_addon(file))
                    .raw(hdr::Tool::from_module(file).map_or(-1, |tool| tool as i32));
                cases.ask("file", &[&file, &folder, &product], f.0);
            }
        }
    }
}

fn cards(cases: &mut Cases, r: &mut Random) {
    let vendor = *r.pick(&[other_gpu::Vendor::Amd, other_gpu::Vendor::Intel]);
    let displays: Vec<other_gpu::Display> = (0..r.int(0, 3))
        .map(|_| other_gpu::Display {
            supported: !r.chance(4),
            on: !r.chance(3),
            min_hz: *r.pick(&[0.0, 40.0, 48.0, 47.952, 60.0, 30.4]),
            max_hz: *r.pick(&[0.0, 60.0, 96.0, 119.88, 144.0, 240.0, 165.3]),
            arc_profile: r.int(-1, 8) as i32,
        })
        .collect();
    let chill = (!r.chance(3)).then_some(other_gpu::Chill {
        on: r.chance(2),
        min_fps: r.int(30, 100) as i32,
        max_fps: r.int(1, 300) as i32,
    });
    let vrr_min = *r.pick(&[48, 40, 47, 60]);
    let text = list(&displays, |d| {
        format!("{},{},{},{},{}", u8::from(d.supported), u8::from(d.on), d.min_hz, d.max_hz, d.arc_profile)
    });
    let gpu = other_gpu::Gpu { vendor, name: "Radeon RX 9070 XT".into(), displays, chill };
    let f = Fields::new()
        .text(other_gpu::tab_label(Some(vendor)))
        .text(other_gpu::hint(vendor))
        .text(gpu.status(vrr_min))
        .text(gpu.report());
    let (on, min, max) = chill.map_or((false, 0, 0), |chill| (chill.on, chill.min_fps, chill.max_fps));
    let args: [&dyn std::fmt::Display; 7] =
        [&if vendor == other_gpu::Vendor::Amd { 1 } else { 2 }, &gpu.name, &text, &u8::from(on), &min, &max, &vrr_min];
    cases.ask("card", &args, f.0);
}

fn hdr_facts(cases: &mut Cases, r: &mut Random) {
    let keys =
        ["AutoHDREnable=", "BufferUpgradeOverride=", "SwapEffectUpgradeEnable=", "XAutoHDREnable=", "AutoHDREnable"];
    let mut text = String::new();
    for _ in 0..r.int(0, 4) {
        let _ = write!(
            text,
            "{}{}{}",
            r.pick(&keys),
            r.pick(&["1", "2097", "2096", "0", "", "x", "01"]),
            r.pick(&[";", " ", ""])
        );
    }
    let text = if r.chance(4) { r.damage(&text) } else { text };
    cases.ask("auto", &[&text], Fields::new().flag(hdr::auto_hdr_on(&text)).flag(hdr::auto_hdr_forced(&text)).0);

    let (known, hdr_on, running) = (!r.chance(5), !r.chance(3), !r.chance(6));
    let mut nits = || *r.pick(&[0, 80, 203, 797, 1500]);
    let mut display =
        hdr::Display { hdr_on, peak_nits: nits(), full_frame_nits: nits(), sdr_white_nits: nits(), calibrated: None };
    let calibrated = r.int(-1, 1);
    display.calibrated = (calibrated >= 0).then_some(calibrated == 1);
    let signal = r.int(0, 3) as usize;
    let made_by = r.int(0, 2) as usize;
    let all = [hdr::Tool::RenoDx, hdr::Tool::Luma, hdr::Tool::AutoHdrAddon, hdr::Tool::SpecialK];
    let rtx = r.int(-1, 1);
    let (global, forced) = (r.chance(3), r.chance(5));
    let game = hdr::Game {
        name: r.pick(&["", "Hogwarts Legacy"]).to_string(),
        signal: [None, Some(hdr::Signal::Sdr), Some(hdr::Signal::Scrgb), Some(hdr::Signal::Hdr10)][signal],
        guessed: r.chance(4),
        made_by: [hdr::MadeBy::Game, hdr::MadeBy::Flatline, hdr::MadeBy::Phosphor][made_by],
        tools: (0..r.int(0, 2)).map(|_| *r.pick(&all)).collect(),
        reshade: r.chance(3),
        rtx_hdr: rtx == 1,
        auto_hdr: global || forced,
    };
    let (d, g) = (known.then_some(&display), running.then_some(&game));
    // Motion clarity is an Experimental feature, which this version leaves out.
    let about_game = hdr::game_summary(g).replace("limiter runs", "limiter or motion clarity runs");
    let mut f = Fields::new().text(hdr::display_summary(d)).text(about_game).text(hdr::fix_idle_text(&game));
    for note in hdr::notes(d, g) {
        f = f.flag(note.kind == hdr::NoteKind::Warning).flag(note.kind == hdr::NoteKind::Game).text(note.text);
    }
    let tools = list(&Vec::from_iter(&game.tools), |tool| (**tool as i32).to_string());
    let args: [&dyn std::fmt::Display; 16] = [
        &u8::from(known),
        &u8::from(hdr_on),
        &display.peak_nits,
        &display.full_frame_nits,
        &display.sdr_white_nits,
        &calibrated,
        &u8::from(running),
        &game.name,
        &signal,
        &u8::from(game.guessed),
        &made_by,
        &tools,
        &u8::from(game.reshade),
        &rtx,
        &u8::from(global),
        &u8::from(forced),
    ];
    cases.ask("hdr", &args, f.0);
}

fn mods_text(mods: &[&hdr::Mod]) -> String {
    let fields = |f: Fields, m: &&hdr::Mod| {
        f.raw(m.source as i32).text(&m.name).text(&m.group).text(&m.link).flag(m.in_progress).text(&m.warning)
    };
    mods.iter().fold(Fields::new(), fields).0
}

const TITLES: [&str; 14] = [
    "Final Fantasy VII Remake",
    "Final Fantasy VII Remake: Intergrade",
    "The Witcher 3",
    "witcher 3",
    "Content Warning",
    "Content",
    "Hades",
    "Hades II",
    "ABZÛ",
    "Cyberpunk 2077",
    "Cyberpunk",
    "The",
    "Horizon Zero Dawn™ Remastered",
    "HorizonZeroDawn",
];

fn hdr_mods(cases: &mut Cases, r: &mut Random) {
    const HEADINGS: [&str; 9] = [
        "# List",
        "## Completed Mods",
        "## WIP Mods",
        "## Planned",
        "### Deprecated mods",
        "## [Unity Engine](https://github.com/clshortfuse/renodx/wiki/Unity)",
        "## Unreal Engine *Extended*",
        "#tag",
        "## Work in progress",
    ];
    const LINKS: [&str; 8] = [
        "",
        "[![Badge](https://img.shields.io/x)](https://github.com/a/b/releases/download/x/m.addon64)",
        "[Nexus](https://www.nexusmods.com/game/mods/1)",
        "[Snapshot](https://clshortfuse.github.io/renodx/renodx-x.addon64) [Page](https://github.com/a/b)",
        "[Bad](https://example.com/x)",
        "![img](https://img.shields.io/y)",
        "[broken](https://github.com/x",
        "<br>`code`",
    ];
    // Notes as the lists word them.
    const NOTES: [&str; 8] = [
        "",
        "Risk of an online ban",
        "Anti-cheat  may\tkick you",
        "Works with **EasyAntiCheat** off",
        "Urban setting",
        "Banned online: this note goes on for so long that it has to be cut off somewhere near the end, because no \
         warning should take up more than a line or two of the whole tab, and this one would.",
        "fine",
        "see [notes](https://github.com/z) <br> \u{202e}ban",
    ];
    let mut text = String::new();
    for _ in 0..r.int(0, 3) {
        if !r.chance(5) {
            text += r.pick(&HEADINGS);
            text += *r.pick(&["\n", "\r\n", "\n\n"]);
        }
        text += *r.pick(&["| Name | Status | Notes |\n", "|Game|Links|\n", "| A | Name | note |\r\n", "| x |\n", ""]);
        text += *r.pick(&["|---|:---:|---|\n", "", "| - |\n"]);
        for _ in 0..r.int(0, 5) {
            let status = *r.pick(&[":white_check_mark:", ":construction:", "\u{1F6A7}", "\u{1F4A1}", ":bulb:", ""]);
            let (title, link, note) = (r.pick(&TITLES), r.pick(&LINKS), r.pick(&NOTES));
            let _ = match r.int(0, 3) {
                0 => writeln!(text, "| [{title}](https://github.com/m/{}) | {status} {link} | {note} |", r.int(1, 9)),
                1 => writeln!(text, "| {link} | {title} | {note} |"),
                2 => writeln!(text, "|{title}|{status}"),
                _ => writeln!(text, "| {title} {link} | {status} | {note} |"),
            };
        }
        if r.chance(4) {
            text += "Some text.\n";
        }
    }
    let text = if r.chance(4) && !text.contains("Banned") { r.damage(&text) } else { text };
    let names = r.some(&TITLES, 3);
    let page = "https://github.com/clshortfuse/renodx/wiki/Mods";
    let mods = hdr::parse_mods(&text, hdr::Source::Luma, page);
    let found = hdr::match_mods(&mods, &names);
    let answer = format!("{} / {}", mods_text(&mods.iter().collect::<Vec<_>>()), mods_text(&found));
    cases.ask("mods", &[&text, &page, &joined(&names)], answer);

    let title = r.pick(&TITLES).to_string();
    let title = r.damage(&title);
    cases.ask("key", &[&title], hdr::mod_key(&title));

    let host = *r.pick(&[
        "github.com",
        "GitHub.com",
        "x.github.io",
        "a.b.github.io",
        "evilgithub.com",
        "www.nexusmods.com",
        "github.com:443",
        "me@github.com",
        "raw.githubusercontent.com",
        "github.com.evil.org",
        "",
    ]);
    let path = *r.pick(&[
        "",
        "/a/b",
        "/a/releases/download/1/x",
        "/x.zip",
        "/x.ZIP?raw=1",
        "/x.zip/page",
        "/a b",
        "/a#x.exe",
        "/a\"",
        "?x.dll",
    ]);
    let url = format!("{}{host}{path}", r.pick(&["https://", "https://", "http://", "HTTPS://", ""]));
    let url = if r.chance(3) && !host.contains("github.io") { r.damage(&url) } else { url };
    let f = Fields::new().flag(hdr::is_allowed_link(&url)).flag(hdr::is_download_link(&url));
    cases.ask("link", &[&url], f.0);

    let parts = [
        "C:",
        "SteamLibrary",
        "steamapps",
        "common",
        "Hades II",
        "Content",
        "Retail",
        "x86",
        "XboxGames",
        "Games",
        "GOG Games",
        "WindowsApps",
        "Maker.Game_1.0.0.0_x64__abc",
        "Binaries",
        "Win64",
        "bin",
        "Epic Games",
        "Hades",
        "",
    ];
    let path = format!(
        "{}game.exe",
        r.some(&parts, 7).iter().fold(String::new(), |path, part| path + part + r.pick(&["\\", "/", "\\"]))
    );
    let f = hdr::game_names_from_path(&path).iter().fold(Fields::new(), |f, name| f.text(name));
    cases.ask("names", &[&path], f.0);

    let exe = *r.pick(&[
        "Hades.exe",
        "Hogwarts-Win64-Shipping.exe",
        "game-WinGDK-Shipping.exe",
        "x",
        "a.b.exe",
        "-win32-shipping",
    ]);
    let beside = r.some(
        &["Hades_Data", "UnityPlayer.dll", "GameAssembly.dll", "readme.txt", "x_data", "a_Data", "a.b_data", "Engine"],
        3,
    );
    let engine = hdr::Engine::detect(exe, &beside);
    let general = engine.map(hdr::Engine::general_mod);
    let number = engine.map_or(0, |engine| if engine == hdr::Engine::Unity { 1 } else { 2 });
    let answer = format!("{number}{}", mods_text(&general.iter().collect::<Vec<_>>()));
    cases.ask("engine", &[&exe, &joined(&beside)], answer);
}

fn presets(cases: &mut Cases, r: &mut Random) {
    // Every setting's name, from the tables.
    let source = include_str!("../src/reshade_preset.rs");
    let setting =
        |text: &&str| text.len() > 4 && text.bytes().all(|c| c.is_ascii_uppercase() || c.is_ascii_digit() || c == b'_');
    let keys: Vec<&str> = source.split('"').filter(setting).collect();
    const DECIDING: [&str; 9] = [
        "IN_COLOR_SPACE",
        "AUTO_HDR_METHOD",
        "AUTO_HDR_MAX_NITS",
        "HDR_TONEMAP",
        "INPUT_TRANSFER",
        "HDR_BOOST",
        "TONEMAP_ENABLED",
        "GAMMA_CORRECTION",
        "OUTPUT_WHITE_LEVEL_NITS",
    ];
    // Plain decimal numbers of a size a slider can have.
    const VALUES: [&str; 22] = [
        "0",
        "1",
        "2",
        "3",
        "4",
        "5",
        "6",
        "0.5",
        "1.000000",
        "80.000000",
        "203.5",
        "750",
        "1500.4",
        "50000",
        "-3",
        "+4",
        ".5",
        "2,3,4",
        "1.5x",
        "1e3",
        "12e",
        "abc",
    ];
    let mut text = String::from(if r.chance(4) { "\u{feff}" } else { "" });
    let techniques = [
        "AdvancedAutoHDR@AdvancedAutoHDR.fx",
        "RenoFX@RenoFXHDRToolkit.fx",
        "RenoFX",
        "Bloom@Bloom.fx",
        "advancedautohdr",
        "RenoFX2@x.fx",
        "",
    ];
    if !r.chance(5) {
        let _ = writeln!(
            text,
            "{}={}",
            r.pick(&["Techniques", "techniques", "TechniqueSorting"]),
            r.some(&techniques, 3).join(",")
        );
    }
    for _ in 0..r.int(0, 3) {
        let section = r.pick(&[
            "AdvancedAutoHDR.fx",
            "RenoFXHDRToolkit.fx",
            "Shaders\\renofxhdrtoolkit.fx",
            "Bloom.fx",
            " advancedautohdr2.fx ",
        ]);
        let _ = writeln!(text, "[{section}{}", r.pick(&["]", "]", "] ; x", ""]));
        for _ in 0..r.int(0, 12) {
            let key = if r.chance(2) { r.pick(&DECIDING) } else { r.pick(&keys) };
            let space = *r.pick(&["", "", " "]);
            let _ =
                write!(text, "{space}{key}{space}={space}{}{}", r.pick(&VALUES), r.pick(&["\n", "\r\n", "\n;x=1\n"]));
        }
    }
    let result = reshade_preset::import(text.as_bytes());
    let mut rule =
        Rule { hdr_peak: 777, sdr_hdr_peak: 777, hdr_game_peak: 888, sdr_hdr_limit: r.chance(2), ..Rule::default() };
    let limit = u8::from(rule.sdr_hdr_limit);
    let mut f = Fields::new().text(result.effect.map_or("", reshade_preset::Effect::name)).flag(result.effect_on);
    f = f.flag(result.change.is_some()).text(&result.note);
    f = result.applied.iter().fold(f, |f, line| f.text(line)).text("skipped");
    f = result.skipped.iter().fold(f, |f, line| f.text(line));
    if let Some(change) = result.change {
        change.apply(&mut rule);
    }
    f = f
        .flag(rule.hdr_fix)
        .flag(rule.hdr_black_floor)
        .flag(rule.hdr_tonemap)
        .raw(rule.hdr_peak)
        .raw(rule.hdr_brightness);
    f = f
        .raw(rule.hdr_game_peak)
        .flag(rule.sdr_hdr)
        .raw(rule.sdr_hdr_peak)
        .flag(rule.sdr_hdr_limit)
        .flag(rule.sdr_hdr_srgb);
    cases.ask("preset", &[&text, &limit], f.raw(rule.sdr_hdr_highlights as i32).0);
}

fn small(cases: &mut Cases, r: &mut Random) {
    // Dropped events: the counts go up, and may run over.
    let mut counter = trace_loss::Counter::default();
    let mut total = trace_loss::Loss::default();
    let (mut events, mut buffers) = (r.pick(&[0, 5, u32::MAX - 3]).to_owned(), 0u32);
    let mut steps = Vec::new();
    let mut f = Fields::new();
    for _ in 0..r.int(0, 4) {
        if r.chance(5) {
            counter = trace_loss::Counter::default();
            steps.push("restart".to_string());
            continue;
        }
        events = events.wrapping_add(r.int(0, 3) as u32);
        buffers = buffers.wrapping_add(r.int(0, 1) as u32);
        let more = counter.update(events, buffers);
        total.add(more);
        steps.push(format!("{events},{buffers}"));
        f = f.raw(more.events).raw(more.buffers);
    }
    f = f.text(total.warning().unwrap_or_default()).text(total.report());
    cases.ask("loss", &[&steps.join("\u{1f}")], f.0);

    let key = "STEAM_FOSSILIZE_PIPELINE_USE_DUMP_PATH=";
    let entries = [
        key.to_string(),
        format!("{key}1"),
        format!("{key} \t"),
        format!("{} x", key.to_lowercase()),
        "PATH=C:\\".into(),
        format!("X{key}1"),
        "=C:=C:\\".into(),
    ];
    let mut block = String::new();
    for _ in 0..r.int(0, 4) {
        block += r.pick(&entries);
        block.push('\0');
        if r.chance(8) {
            block.push('\0');
        }
    }
    let block = if r.chance(5) { r.damage(&block) } else { block };
    cases.ask("environment", &[&block], u8::from(overlays::fossilize_every_frame(&block)));

    let paths = ["C:\\Games\\a.exe", "c:\\games\\A.exe", "D:\\b.exe", ""];
    let (heap, game) = (r.some(&paths, 3), *r.pick(&paths));
    cases.ask("heap", &[&joined(&heap), &game], u8::from(overlays::fth_lists_game(&heap, game)));

    let (limit, denominator) =
        (*r.pick(&[-5, 0, 1, 60, 5994, 143_856, i32::MAX]), *r.pick(&[-1, 0, 1, 2, 100, 1000, 7]));
    cases.ask("rtss", &[&limit, &denominator], overlays::rtss_limit_fps(limit, denominator));

    let (peak, gain) = (*r.pick(&[-1, 0, 1, 400, 1000, 10_000, i32::MAX]), r.int(50, 200) as f64 / 100.0);
    let target = *r.pick(&[0.0, 99.0, 100.0, 400.0, 399.5, 1000.0, 20_000.0]);
    let source = hdr_fix::source_nits(peak, gain);
    cases.ask("fit", &[&peak, &gain, &target], Fields::new().number(source).flag(hdr_fix::needs_fit(source, target)).0);

    let on = r.chance(2);
    let mut nits = || *r.pick(&[-1i32, 0, 80, 199, 200, 201, 500, 797, 10_000]);
    let (full, white, peak, chosen, display) = (nits(), nits(), nits(), nits(), nits());
    let budget = sdr_hdr::budget_nits(on, full.into(), white.into(), peak.into());
    let f = Fields::new().number(budget).raw(sdr_hdr::peak_for(chosen, display));
    cases.ask("stretch", &[&u8::from(on), &full, &white, &peak, &chosen, &display], f.0);

    let reflex = r.int(0, 2) as usize;
    let known = [None, Some(true), Some(false)][reflex];
    let mut yes = || !r.chance(4);
    let mut s = driver_pacing::Situation {
        setting_on: yes(),
        flatline_paces: yes(),
        low_latency: yes(),
        nvidia: yes(),
        game64: yes(),
        reflex: known,
        ..Default::default()
    };
    s.setting_on &= r.chance(2);
    s.present_api = *r.pick(&[0, 9, 10, 11, 12, 20]);
    let cap = *r.pick(&[0.0, -1.0, 60.0, 141.5]);
    let state = *r.pick(&driver_pacing::State::ALL);
    let f = Fields::new()
        .raw(driver_pacing::request(s.setting_on, s.low_latency, cap, known) as i32)
        .flag(s.offered())
        .text(state.text().unwrap_or_default());
    let flags = [s.setting_on, s.flatline_paces, s.low_latency, s.nvidia, s.game64].map(u8::from);
    let args: [&dyn std::fmt::Display; 9] =
        [&flags[0], &flags[1], &flags[2], &flags[3], &flags[4], &s.present_api, &cap, &reflex, &(state as i32)];
    cases.ask("driver", &args, f.0);
}
