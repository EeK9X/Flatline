//! What Flatline measures and says about a game: frames, frame generation, the way to the screen, overlays and HDR.

mod common;

use common::Random;
use flatline_core::frame_gen::{Event, EventKind, History, Meter, Rates, Summary, tool};
use flatline_core::frames::{Analyzer, FlickerRisk, Frame, Stats, flag};
use flatline_core::overlays::{self, Kind, Overlay};
use flatline_core::presentation::{self, Grade};
use flatline_core::reshade_preset::{self, Change, Effect};
use flatline_core::rules::{Highlights, Rule};
use flatline_core::trace_loss::{Counter, Loss};
use flatline_core::{driver_pacing, hdr, hdr_fix, other_gpu, sdr_hdr};
use std::collections::BTreeSet;

const TICKS: u64 = 10_000_000;
const CHAIN: u64 = 0x1A2B3C;

struct Session {
    analyzer: Analyzer,
    now: u64,
}

impl Session {
    fn new() -> Self {
        Self { analyzer: Analyzer::new(TICKS, 48.0), now: 1000 }
    }

    /// Frames that are all shown, with these times.
    fn feed(&mut self, times: impl IntoIterator<Item = f64>) -> &mut Self {
        for ms in times {
            self.now += (ms * 1e4).round() as u64;
            self.analyzer.add(shown(self.now, CHAIN, ms));
        }
        self
    }

    fn steady(&mut self, ms: f64, count: usize) -> &mut Self {
        self.feed(std::iter::repeat_n(ms, count))
    }

    fn stats(&self) -> Stats {
        self.analyzer.stats()
    }
}

fn shown(qpc: u64, swap_chain: u64, ms: f64) -> Frame {
    Frame { qpc, swap_chain, present_ms: ms as f32, display_ms: ms as f32, until_displayed_ms: 5.0, flags: 0 }
}

fn near(a: f64, b: f64, tolerance: f64) -> bool {
    (a - b).abs() <= tolerance
}

#[test]
fn steady_frames_are_flat() {
    let s = Session::new().steady(7.25, 1000).stats();
    assert_eq!((s.swap_chain, s.frames, s.dropped, s.rated), (CHAIN, 1000, 0, 992));
    assert_eq!((s.p99_ms, s.max_ms, s.flatness_pct), (7.25, 7.25, 100.0));
    assert_eq!((s.spikes, s.swings, s.lfc_crossings, s.uneven_episodes), (0, 0, 0, 0));
    assert_eq!((s.flicker_score, s.flicker_risk), (0, Some(FlickerRisk::Low)));
    assert!(near(s.avg_fps, 1000.0 / 7.25, 1e-9) && near(s.seconds, 999.0 * 0.00725, 1e-9));
}

/// Numbers worked out with NumPy.
#[test]
fn sixty_fps_with_stutters() {
    let s = Session::new().feed((0..1000).map(|i| if i % 100 == 50 { 33.333 } else { 16.667 })).stats();
    let found = [s.avg_ms, s.avg_fps, s.p50_ms, s.p99_ms, s.max_ms, s.low01_fps];
    for (found, right) in found.into_iter().zip([16.83366, 59.40479, 16.667, 16.83366, 33.333, 30.000]) {
        assert!(near(found, right, 1e-3), "{found} {right}");
    }
    assert_eq!(s.spikes, 10);
}

#[test]
fn what_counts_as_a_spike_a_swing_or_uneven() {
    let jitter = (0..6000).map(|i| 8.33 + f64::from((i * 7919) % 21 - 10) / 10.0);
    let judder = |times: usize| [16.7, 33.3].into_iter().cycle().take(times * 2);
    // Spikes, swings, stretches of doubled frames and uneven ones.
    let cases = [
        // The stall also moves the average; 1.75 ms more is no spike.
        ("a stall", [1, 1, 1, 0], Session::new().steady(7.25, 200).feed([30.0]).steady(7.25, 200).feed([9.0]).stats()),
        ("jitter", [0, 0, 0, 0], Session::new().feed(jitter).stats()),
        (
            "alternating",
            [0, 0, 0, 0],
            Session::new().feed((0..600).map(|i| if i % 2 == 0 { 9.5 } else { 7.0 })).stats(),
        ),
        ("a new scene", [0, 0, 0, 0], Session::new().steady(8.0, 300).feed([3000.0]).steady(16.0, 300).stats()),
        ("short of a pause", [1, 1, 1, 0], Session::new().steady(8.0, 500).feed([1900.0]).stats()),
        (
            "two episodes",
            [0, 0, 60, 2],
            Session::new().steady(16.7, 200).feed(judder(30)).steady(16.7, 120).feed(judder(30)).stats(),
        ),
    ];
    for (name, right, s) in cases {
        let found = [s.spikes, s.swings, s.lfc_crossings, s.uneven_episodes];
        assert_eq!(found[2..], right[2..], "{name}");
        if right[3] == 0 {
            assert_eq!(found[..2], right[..2], "{name}");
        }
    }

    // 120 and 90 fps by turns: the refresh rate really moves.
    let mut session = Session::new();
    for block in 0..120 {
        session.steady(if block % 2 == 0 { 8.33 } else { 11.1 }, 54);
    }
    let s = session.stats();
    assert!(s.swings >= 100 && s.flicker_score >= 45 && s.flicker_risk != Some(FlickerRisk::Low));
}

#[test]
fn doubled_frames_count_by_stretch_and_by_time() {
    let mut session = Session::new();
    session.steady(16.0, 50).steady(25.0, 40).steady(16.0, 50).steady(22.0, 10).steady(16.0, 50);
    let s = session.stats();
    assert_eq!(s.lfc_crossings, 2);
    assert!(near(s.lfc_time_pct, 1220.0 / 3620.0 * 100.0, 1e-9) && s.low_rate_time_pct == 100.0);

    // The display's refresh rate gets known in the middle of one stretch.
    session = Session::new();
    session.steady(25.0, 40).analyzer.set_doubling(144.0, flatline_core::gsync::SPLIT_DEFAULT);
    assert_eq!(session.steady(25.0, 40).stats().lfc_crossings, 1);
    // 50 fps is above the display's lowest rate, but the driver doubles it all the same.
    assert_eq!(session.steady(8.0, 200).steady(20.0, 40).stats().lfc_crossings, 2);
}

#[test]
fn pauses_are_counted_apart() {
    let mut session = Session::new();
    let s = session.steady(8.0, 500).feed([6000.0]).steady(8.0, 500).stats();
    assert_eq!((s.frames, s.pauses, s.pause_seconds, s.max_ms, s.low01_fps), (1001, 1, 6.0, 8.0, 125.0));
    assert!(s.report("Session", &Summary::default()).contains("\nUneven pacing 0 · Pauses 1 (6.0 s)\n"));
    assert_eq!(s.rows(&Summary::default())[10], ("Uneven pacing / pauses", "0 / 1 (6.0 s)".into()));
    assert!(session.analyzer.frames()[500].has(flag::PAUSE));
}

#[test]
fn the_busiest_swap_chain_counts() {
    let mut session = Session::new();
    session.steady(10.0, 100);
    let dropped = Frame { until_displayed_ms: 0.0, display_ms: 0.0, ..shown(session.now + 50_000, CHAIN, 5.0) };
    session.analyzer.add(dropped);
    (1..=10).for_each(|i| session.analyzer.add(shown(i * 1_000_000, 0x99, 100.0)));
    let s = session.stats();
    assert_eq!((s.swap_chain, s.frames, s.dropped), (CHAIN, 101, 1));
    assert_eq!((s.display_intervals, s.present_intervals), (100, 101));

    // However many swap chains come and go.
    (0..1000).for_each(|chain| session.analyzer.add(shown(session.now, 0x1_0000 + chain, 5.0)));
    assert_eq!(session.stats().frames, 101);
}

#[test]
fn recent_frames_are_the_last_seconds() {
    let mut session = Session::new();
    session.steady(20.0, 1000).steady(10.0, 1000);
    let recent = session.analyzer.recent_stats(5.0);
    assert_eq!((recent.avg_fps, recent.frames), (100.0, 501));
    assert_eq!(session.analyzer.recent_frames(5.0).count(), 501);

    // A slow window beside the game, whose frames arrive long after they were shown.
    let mut session = Session::new();
    for i in 0..1000 {
        session.steady(10.0, 1);
        if i % 90 == 0 {
            session.analyzer.add(shown(session.now.saturating_sub(4 * TICKS), 0x99, 900.0));
        }
    }
    assert_eq!(session.analyzer.recent_frames(2.0).count(), 201);
}

#[test]
fn a_long_session_keeps_its_numbers_and_the_newest_frames() {
    let mut session = Session::new();
    session.analyzer.max_frames = 100;
    let s = session.steady(20.0, 150).steady(10.0, 100).stats();
    assert!(session.analyzer.truncated() && (90..=100).contains(&session.analyzer.frames().len()));
    assert_eq!(session.analyzer.frames().last().map(|f| f.qpc), Some(session.now));
    assert_eq!((s.frames, s.p50_ms, s.avg_ms), (250, 20.0, 16.0));
    assert!(near(session.analyzer.session_seconds(), 3.98, 1e-9));
}

/// Times that don't fall on a tick of Windows' clock: within half a tick, 0.00005 ms, of sorting every frame time.
#[test]
fn session_percentiles_are_as_good_as_sorted_ones() {
    let mut r = Random::new();
    for count in [1, 2, 3, 9, 100, 1001, 20_000] {
        let mut session = Session::new();
        let mut times: Vec<f32> = (0..count)
            .map(|_| {
                let ms = r.next() as f32 / (1u64 << 53) as f32;
                let scale = *r.pick(&[1.0, 8.0, 30.0, 104.9, 1999.0]);
                ms * scale + 0.001
            })
            .collect();
        for ms in &times {
            session.analyzer.add(Frame { present_ms: *ms, ..shown(1, CHAIN, 0.0) });
        }
        times.sort_by(f32::total_cmp);
        let exact = |p: f64| {
            let position = p * (count - 1) as f64;
            let at = |i: usize| f64::from(times[i.min(count - 1)]);
            let low = position as usize;
            at(low) + (at(low + 1) - at(low)) * position.fract()
        };
        let s = session.stats();
        for (found, p) in [(s.p50_ms, 0.5), (s.p99_ms, 0.99), (1000.0 / s.low01_fps, 0.999)] {
            assert!(near(found, exact(p), 0.000_051), "{count} frames, {p}: {found} {}", exact(p));
        }
    }
}

#[test]
fn the_report_and_the_files() {
    let none = Stats::default();
    assert_eq!(none.report("Session", &Summary::default()), "Session\nNo frames yet.");
    assert_eq!(none.rows(&Summary::default())[0], ("Frames", "—".into()));

    let mut session = Session::new();
    let s = session.steady(8.0, 500).stats();
    let report = s.report("Session", &Summary::default());
    assert!(report.starts_with("Session\nFrames: 500 in 4.0 s\n") && report.ends_with("\nFlicker risk: LOW (0/100)"));
    assert!(report.lines().count() == 11 && report.lines().all(|line| line.chars().count() <= 40), "two fit in a row");
    let generated = Summary {
        samples: 60,
        found: true,
        generating_pct: 100.0,
        rates: Some(Rates { real_fps: 31.25, shown_fps: 125.0 }),
    };
    assert_eq!(s.rows(&generated)[3].1, "31 / 94 · 4x");
    let row = flatline_core::frames::session_log_row("2026-11-05 21:14:03", "a, b.exe", 7, false, &s, &generated);
    assert!(row.starts_with("2026-11-05 21:14:03,\"a, b.exe\",7,4.0,500,0,125.00,"), "{row}");
    assert!(row.ends_with(",LOW,0,0,0,0.0,31.2,93.8,100.0\n"), "{row}");
    let header = flatline_core::frames::SESSION_LOG_HEADER;
    assert_eq!(row.matches(',').count(), header.matches(',').count() + 1);

    let mut session = Session::new();
    session.now = 1000;
    session.steady(10.0, 2);
    session.analyzer.add(Frame { until_displayed_ms: 0.0, display_ms: 0.0, ..shown(301_000, CHAIN, 10.0) });
    let mut history = History::default();
    history.add(201_000, Some(Rates { real_fps: 50.0, shown_fps: 100.0 }), tool::DLSS);
    let mut csv = Vec::new();
    flatline_core::frames::write_csv(&mut csv, &session.analyzer, "game.exe", 42, &history).unwrap();
    let csv = String::from_utf8(csv).unwrap();
    let lines: Vec<&str> = csv.lines().collect();
    assert_eq!(lines[1], "game.exe,42,0x1A2B3C,101000,0.000000,10.0000,10.0000,5.0000,0,0,0,0,0,0,0,0,0,0,50.0,50.0");
    assert_eq!(lines[3], "game.exe,42,0x1A2B3C,301000,0.020000,10.0000,NA,NA,1,0,0,0,0,0,0,0,0,0,NA,NA");
    assert!(lines.iter().all(|line| line.matches(',').count() == lines[0].matches(',').count()));
}

#[test]
fn a_present_mon_recording_is_read_and_compared() {
    use flatline_core::frames::{compare_with_present_mon, read_present_mon};
    let header = "Application,SwapChainAddress,TimeInQPC,MsBetweenPresents,MsBetweenDisplayChange,MsUntilDisplayed";
    let csv = format!(
        "\u{feff}{header}\r\n\"a, b\",0x1A2B3C,1000,7.2500,NA,9.5\r\na,0x1A2B3C,73500,7.25,7.25,NA\r\na,short\r\n\
         a,99,1e9,1,1,1\na,0x1A2B3C,18446744073709551616,1,1,1\na,x,5,inf,nan,-3\n"
    );
    let frames = read_present_mon(&csv).unwrap();
    let read: Vec<_> = frames.iter().map(|f| (f.qpc, f.swap_chain, f.present_ms, f.display_ms, f.shown())).collect();
    assert_eq!(read, [(1000, CHAIN, 7.25, 0.0, true), (73_500, CHAIN, 7.25, 7.25, false), (5, 0, 0.0, 0.0, false)]);
    for (csv, error) in [("", "empty"), ("a,b\n1,2\n", "--qpc_time"), ("TimeInQPC\n1\n", "2.x"), (header, "no frames")]
    {
        assert!(read_present_mon(csv).unwrap_err().contains(error));
    }

    // Flatline ran longer, with slower frames before and after.
    let mut session = Session::new();
    session.steady(16.0, 125).steady(7.25, 2000).steady(16.0, 125);
    let mut recording = session.analyzer.frames()[125..2125].to_vec();
    let (matches, report) = compare_with_present_mon(&session.analyzer, &recording);
    assert!(matches && report.starts_with("MATCH") && report.contains("\nFrames: 2,000 vs 2,000 (+0.00%)"), "{report}");
    recording.iter_mut().for_each(|frame| frame.present_ms = 8.0);
    let (matches, report) = compare_with_present_mon(&session.analyzer, &recording);
    assert!(!matches && report.contains("\nAverage fps: 137.93 vs 125.00 (+10.34%)"), "{report}");
    assert!(!compare_with_present_mon(&session.analyzer, &[]).0);
}

/// Two seconds of presents or events: how many a second, the kind (None: a present), and the value of number `i`.
type Stream<'a> = (f64, Option<EventKind>, &'a dyn Fn(u64) -> u64);

/// Frames a second; None: unknown.
type RealShown = Option<(f64, f64)>;

fn meter(streams: &[Stream]) -> Meter {
    let mut events: Vec<(u64, Option<EventKind>, u64)> = Vec::new();
    for (fps, kind, value) in streams {
        events.extend((0..(fps * 2.0) as u64).map(|i| ((i as f64 / fps * 1e7) as u64 + 1, *kind, value(i))));
    }
    events.sort_by_key(|event| event.0);
    let mut meter = Meter::new(TICKS);
    for (qpc, kind, value) in events {
        match kind {
            Some(kind) => meter.add_event(Event { qpc, value, kind }),
            None => meter.add_present(qpc, value),
        }
    }
    meter
}

#[test]
fn real_and_generated_frames_are_told_apart() {
    use EventKind::*;
    let one: &dyn Fn(u64) -> u64 = &|_| 1;
    let number: &dyn Fn(u64) -> u64 = &|i| i;
    let repeated: &dyn Fn(u64) -> u64 = &|i| i / 2;
    let named: &dyn Fn(u64) -> u64 = &|i| if i % 4 == 0 { 1 } else { 101 };
    let fluid: &dyn Fn(u64) -> u64 = &|_| 100;
    let xess: &dyn Fn(u64) -> u64 = &|_| 50;
    let other: &dyn Fn(u64) -> u64 = &|_| 2;
    let game = |fps| (fps, None, one);
    // The streams, the tools, and the real and shown frames; None: unknown.
    let cases: [(&str, Vec<Stream>, u32, RealShown); 14] = [
        ("DLSS 4x", vec![game(240.0), (60.0, Some(MarkerPresent), number)], tool::DLSS, Some((60.0, 240.0))),
        (
            "a number counts once",
            vec![game(120.0), (120.0, Some(MarkerRender), repeated)],
            tool::FSR,
            Some((60.0, 120.0)),
        ),
        ("DLSS off", vec![game(120.0), (120.0, Some(MarkerPresent), number)], tool::DLSS, Some((120.0, 120.0))),
        ("no tool", vec![game(120.0), (60.0, Some(MarkerPresent), number)], 0, Some((120.0, 120.0))),
        ("a loading screen", vec![game(240.0), (10.0, Some(MarkerPresent), number)], tool::DLSS, None),
        (
            "unread DLLs, a clear case",
            vec![game(120.0), (60.0, Some(MarkerPresent), number)],
            tool::UNREADABLE,
            Some((60.0, 120.0)),
        ),
        ("named types", vec![game(200.0), (200.0, Some(TypedPresent), named)], tool::FSR, Some((50.0, 200.0))),
        (
            "only generated ones named",
            vec![game(200.0), (100.0, Some(TypedPresent), xess)],
            tool::XESS,
            Some((100.0, 200.0)),
        ),
        ("the driver's", vec![game(100.0), (100.0, Some(DriverFrame), fluid)], tool::AMD_DRIVER, Some((100.0, 200.0))),
        (
            "the driver's report of a present",
            vec![game(100.0), (100.0, Some(DriverFrame), xess)],
            tool::AMD_DRIVER,
            Some((100.0, 100.0)),
        ),
        ("another program", vec![game(60.0), (180.0, Some(OtherPresent), other)], tool::LOSSLESS, Some((60.0, 180.0))),
        ("only scaled", vec![game(60.0), (60.0, Some(OtherPresent), other)], tool::LOSSLESS, Some((60.0, 60.0))),
        ("no trace", vec![game(120.0)], tool::SMOOTH_MOTION, None),
        ("a launcher beside the game", vec![game(120.0), (30.0, None, other)], 0, Some((120.0, 120.0))),
    ];
    for (name, streams, tools, right) in cases {
        let found = meter(&streams).rates(tools);
        assert_eq!(found.is_some(), right.is_some(), "{name}");
        if let (Some(found), Some((real, shown))) = (found, right) {
            assert!(near(found.real_fps, real, 1.5) && near(found.shown_fps, shown, 1.5), "{name}: {found:?}");
        }
    }
    let text = |real_fps, shown_fps| Rates { real_fps, shown_fps }.generated_text();
    assert_eq!([text(42.6, 170.4), text(60.0, 90.0), text(60.0, 60.0)], ["+127 (4x)", "+30 (1.5x)", "0"]);

    // One broken time far ahead doesn't make it keep everything.
    let mut meter = Meter::new(TICKS);
    meter.add_present(u64::MAX, 1);
    (0..200_000).for_each(|i| meter.add_present(i * 1000, 1));
    assert_eq!((meter.newest_present(), meter.rates(0)), (Some(u64::MAX), None));
}

#[test]
fn readings_add_up_to_the_session() {
    let history = |readings: &[(usize, RealShown, u32)]| {
        let mut history = History::default();
        for (count, rates, tools) in readings {
            for _ in 0..*count {
                let qpc = (history.len() as u64 + 1) * TICKS;
                history.add(qpc, rates.map(|(real_fps, shown_fps)| Rates { real_fps, shown_fps }), *tools);
            }
        }
        history
    };
    let (on, off) = (Some((40.0, 160.0)), Some((60.0, 60.0)));
    let dlss = tool::DLSS;
    let cases = [
        ("a menu first", history(&[(60, off, dlss), (60, on, dlss)]), "40 / 120 · 4x", 50.0),
        ("one stray reading", history(&[(20, off, dlss), (1, on, dlss), (20, off, dlss)]), "Not used", 0.0),
        ("under a hundredth", history(&[(300, off, dlss), (2, on, dlss), (1, off, dlss)]), "Not used", 0.0),
        ("a hundredth", history(&[(198, off, dlss), (2, on, dlss)]), "40 / 120 · 4x", 1.0),
        ("mostly unknown", history(&[(9, on, dlss), (10, None, dlss)]), "—", 0.0),
        ("half unknown", history(&[(10, on, dlss), (10, None, dlss)]), "40 / 120 · 4x", 50.0),
        ("nothing found", history(&[(10, off, 0)]), "None found", 0.0),
        ("nothing yet", history(&[]), "—", 0.0),
    ];
    for (name, history, text, pct) in cases {
        let summary = history.summary();
        assert_eq!((summary.text().as_str(), summary.generating_pct), (text, pct), "{name}");
        // Counting every reading again gives the same.
        assert_eq!(history.recent(1e9, TICKS), summary, "{name}");
    }
    let mut last = history(&[(60, off, dlss), (10, on, dlss)]);
    assert_eq!((last.recent(10.0, TICKS).samples, last.recent(10.0, TICKS).generating_pct), (10, 100.0));
    last.add(70 * TICKS, None, 0);
    assert_eq!(last.len(), 70, "no new frame, no reading");
    let at = |seconds: f64| last.at((seconds * 1e7) as u64, TICKS).map(|s| s.qpc / TICKS);
    assert_eq!([at(3.2), at(0.0), at(-0.0), at(70.1)], [Some(4), Some(1), Some(1), None]);
}

#[test]
fn dropped_events_are_counted_once() {
    let mut counter = Counter::default();
    let mut total = Loss::default();
    assert_eq!(total.report(), Loss::default().report());
    let news: Vec<_> = [(u32::MAX - 1, 0), (u32::MAX - 1, 0), (3, 2)]
        .map(|(events, buffers)| counter.update(events, buffers))
        .into_iter()
        .inspect(|loss| total.add(*loss))
        .map(|loss| (loss.events, loss.buffers))
        .collect();
    assert_eq!(news[1..], [(0, 0), (5, 2)], "the counter ran over");
    assert!(total.warning().is_some_and(|text| text.contains("Windows dropped")));
    assert_eq!(Loss { read: true, ..Loss::default() }.warning(), None);
}

#[test]
fn every_way_to_the_screen_has_its_words() {
    let cases = [
        ("Hardware Composed: Independent Flip", Some(Grade::Best), "BEST — HCIF · hardware overlay plane"),
        ("Hardware: Independent Flip", Some(Grade::Best), "BEST — Independent Flip · direct flip"),
        ("Hardware: Legacy Flip", Some(Grade::Good), "GOOD — Legacy Flip · FSE unconfirmed"),
        ("Composed: Flip", Some(Grade::Good), "GOOD — Composed Flip · DWM composed"),
        ("Hardware: Legacy Copy to front buffer", Some(Grade::Good), "GOOD — Legacy Copy · front-buffer copy"),
        ("Composed: Copy with GPU GDI", Some(Grade::Poor), "POOR — GDI Copy · legacy copy"),
        ("Composed: Copy with CPU GDI", Some(Grade::Poor), "POOR — GDI Copy · legacy copy"),
        ("", None, "WAITING FOR PRESENTATION TELEMETRY"),
        ("Other", None, "WAITING FOR PRESENTATION TELEMETRY"),
    ];
    for (model, grade, heading) in cases {
        assert_eq!(presentation::grade(model, false), grade, "{model}");
        assert_eq!(presentation::Info { model, ..Default::default() }.heading(), heading);
    }
    assert_eq!(presentation::grade("Hardware: Legacy Flip", true), Some(Grade::Best));

    let mut info = presentation::Info { game: true, model: "Composed: Flip", collector: "ETW", ..Default::default() };
    assert_eq!(info.path_text(), "PATH     GOOD — Composed Flip · DWM composed · MPO ? · ETW");
    assert!(!info.summary().contains("registry"));
    info.mpo_off = presentation::mpo_off_setting(None, Some(5));
    assert!(info.summary().ends_with("\nOverlayTestMode in HKLM > SOFTWARE > Microsoft > Windows > Dwm"));
    assert_eq!(presentation::mpo_off_setting(Some(0), Some(4)), None);
    assert_eq!(
        [(2560, 58), (1, 1), (-5, 100)].map(|(size, pct)| presentation::scaled_dimension(size, pct)),
        [1485, 1, 1]
    );
}

#[test]
fn the_graphics_api_comes_from_the_dlls() {
    let api = |dlls: &[&str], runtime: &str, seen: u32| {
        let paths: Vec<String> = dlls
            .iter()
            .map(|dll| if dll.contains('\\') { dll.to_string() } else { format!("C:\\Windows\\System32\\{dll}") })
            .collect();
        presentation::graphics_api(&paths, runtime, seen, "C:\\Windows")
    };
    let cases = [
        (api(&["d3d11.dll", "dxgi.dll"], "DXGI", 0), "DX11"),
        (api(&["d3d11.dll", "d3d12.dll", "D3D12Core.dll"], "DXGI", 0), "DX12"),
        (api(&["d3d11.dll", "d3d12.dll"], "DXGI", 0), "DX12"),
        (api(&["d3d9.dll"], "Direct3D 9", 0), "DX9"),
        // NVIDIA shows Vulkan and OpenGL through DXGI.
        (api(&["vulkan-1.dll", "nvoglv64.dll", "d3d12core.dll"], "DXGI", 0), "Vulkan"),
        (api(&["opengl32.dll", "nvoglv64.dll", "d3d12core.dll"], "DXGI", 0), "OpenGL"),
        (api(&["vulkan-1.dll", "d3d12.dll", "d3d12core.dll"], "DXGI", 0), "DX12"),
        (api(&["D:\\Game\\d3d11.dll", "vulkan-1.dll", "nvoglv64.dll"], "DXGI", 0), "DX11 (DXVK)"),
        (api(&["D:\\Game\\d3d11.dll", "vulkan-1.dll", "nvoglv64.dll"], "", 11), "DX11 (DXVK)"),
        (api(&["D:\\Game\\d3d8.dll", "d3d9.dll"], "Direct3D 9", 9), "DX8"),
        // A folder whose name only starts like Windows' own.
        (api(&["C:\\Windows Games\\X\\d3d9.dll", "vulkan-1.dll", "amdvlk64.dll"], "", 0), "DX9 (DXVK)"),
        (api(&["vulkan-1.dll"], "DXGI", 12), "DX12"),
        (api(&[], "DXGI", 0), "DXGI"),
        (api(&[], "", 0), ""),
    ];
    for (i, (found, right)) in cases.iter().enumerate() {
        assert_eq!(found, right, "case {i}");
    }
}

#[test]
fn other_programs_are_known_by_their_files() {
    assert_eq!(overlays::from_process("msiafterburner.exe"), Some(Overlay::Afterburner));
    assert_eq!(
        (overlays::from_process("discord.exe"), overlays::from_window_process("discord.exe")),
        (None, Some(Overlay::Discord))
    );
    let modules = [
        ("c:\\x\\rtsshooks64.dll", "", Some(Overlay::Rtss)),
        ("d:\\game\\dxgi.dll", "", None),
        ("d:\\game\\dxgi.dll", "reshade", Some(Overlay::Reshade)),
        ("d:\\game\\dxgi.dll", "special k", Some(Overlay::SpecialK)),
        ("d:\\game\\other.dll", "reshade", None),
        ("c:\\ubisoft game launcher\\overlay64.dll", "", Some(Overlay::Ubisoft)),
        ("c:\\ubisoft game launcher\\overlay.dll", "", Some(Overlay::Ubisoft)),
        ("c:\\game\\overlay64.dll", "", None),
    ];
    for (path, product, right) in modules {
        assert_eq!(overlays::from_module(path, product), right, "{path}");
        // What is recognized has to be looked at when it loads.
        assert!(right.is_none() || overlays::is_watched(path.rsplit('\\').next().unwrap()), "{path}");
    }
    assert!(!overlays::is_watched("kernel32.dll") && overlays::is_watched("renodx-game.addon64"));

    let block = |entry: &str| overlays::fossilize_every_frame(&format!("A=b\0{entry}\0PATH=c\0\0"));
    assert!(block("STEAM_FOSSILIZE_PIPELINE_USE_DUMP_PATH=C:\\x"));
    assert!(!block("STEAM_FOSSILIZE_PIPELINE_USE_DUMP_PATH= ") && !block("X=1"));
    assert!(overlays::fth_lists_game(&["c:\\A.exe"], "C:\\a.EXE") && !overlays::fth_lists_game(&[""], ""));
    assert_eq!([(5994, 100), (60, 0), (-1, 1)].map(|(limit, by)| overlays::rtss_limit_fps(limit, by)), [60, 60, 0]);
}

#[test]
fn findings_are_ordered_and_only_conflicts_can_be_closed() {
    let set = |list: &[Overlay]| list.iter().copied().collect::<BTreeSet<_>>();
    let mut state = overlays::State {
        processes: set(&[Overlay::Rtss, Overlay::LosslessScaling, Overlay::GameBar]),
        modules: set(&[Overlay::Rtss, Overlay::Reshade]),
        windows: set(&[Overlay::Discord]),
        rtss_limit: Some(141),
        ..Default::default()
    };
    let kinds = |state: &overlays::State| -> Vec<_> {
        overlays::assess(state).iter().map(|f| (f.overlay, f.kind, f.closable)).collect()
    };
    let right = [
        (Overlay::Rtss, Kind::Conflict, true),
        (Overlay::LosslessScaling, Kind::Conflict, true),
        (Overlay::Discord, Kind::Info, false),
        (Overlay::Reshade, Kind::Info, false),
        (Overlay::GameBar, Kind::Info, false),
    ];
    assert_eq!(kinds(&state), right);
    assert_eq!(overlays::conflict_names(&overlays::assess(&state)), "RTSS and Lossless Scaling");

    // Afterburner would start RTSS again. On a composed way to the screen the window may cost a frame.
    state.processes.insert(Overlay::Afterburner);
    state.composed = true;
    state.fth_active = true;
    let found = kinds(&state);
    assert_eq!(found[0], (Overlay::Rtss, Kind::Conflict, false));
    assert_eq!(found[2..4], [Overlay::Discord, Overlay::FaultTolerantHeap].map(|o| (o, Kind::Latency, false)));
    // RTSS without a limit can stay.
    state.rtss_limit = Some(0);
    assert_eq!(kinds(&state)[0], (Overlay::LosslessScaling, Kind::Conflict, true));

    let blocked = overlays::State { modules_readable: false, ..Default::default() };
    assert!(overlays::report_text(&overlays::assess(&blocked), false).contains("anti-cheat"));
    assert_eq!(overlays::report_text(&[], true), "No other overlays or frame tools seen.\n");
    let phosphor = overlays::State { phosphor: Some((true, 0.42)), ..Default::default() };
    assert!(overlays::assess(&phosphor)[0].summary.contains("about 0.42 ms"));
}

#[test]
fn other_cards_explain_their_range() {
    use other_gpu::{ARC_OFF, Chill, Display, Gpu, Vendor};
    let display = Display { supported: true, on: true, min_hz: 48.0, max_hz: 144.0, arc_profile: 0 };
    let chill = Some(Chill { on: true, min_fps: 60, max_fps: 120 });
    let amd = Gpu { vendor: Vendor::Amd, name: "Radeon".into(), displays: vec![display], chill };
    let text = amd.status(40);
    assert!(
        text.contains("\n• FreeSync: on, 48 to 144 Hz\n• Frame doubling starts below about 51 FPS and stops above 59")
    );
    assert!(
        text.contains("counts doubled frames from 40 Hz. Set 48 in") && !amd.status(48).contains("doubled frames from")
    );
    assert!(amd.report().ends_with("\nRadeon Chill: on, 60 to 120 FPS\n"));
    let displays = vec![Display::default(), Display { arc_profile: ARC_OFF, ..display }];
    let intel = Gpu { vendor: Vendor::Intel, name: "Arc".into(), displays, chill: None };
    assert!(intel.status(48).starts_with("Arc\n• Variable refresh on display 2: on, 48 to 144 Hz, Off profile\n\n"));
    // Too narrow a range to double in.
    let narrow = Gpu { displays: vec![Display { max_hz: 90.0, ..display }], ..amd };
    assert!(!narrow.status(48).contains("doubling starts"));
}

#[test]
fn stacked_hdr_conversions_are_warned_about() {
    use hdr::{Display, Game, MadeBy, NoteKind, Signal, Tool};
    let on = Display { hdr_on: true, peak_nits: 800, calibrated: Some(true), ..Default::default() };
    let sdr = Game { signal: Some(Signal::Sdr), ..Default::default() };
    let modded = Game { tools: [Tool::RenoDx].into(), rtx_hdr: true, ..Default::default() };
    let first = |display: &Display, game: &Game| {
        let notes = hdr::notes(Some(display), Some(game));
        notes.first().map(|note| (note.kind, note.text.split(['.', ',']).next().unwrap().to_string()))
    };
    assert_eq!(
        first(&on, &modded),
        Some((NoteKind::Warning, "RTX HDR is on for this game while RenoDX makes it HDR".into()))
    );
    let both = Game { auto_hdr: true, rtx_hdr: true, ..Default::default() };
    let warning = "RTX HDR and Windows Auto HDR are both on for this game";
    assert_eq!(first(&on, &both), Some((NoteKind::Warning, warning.into())));
    assert_eq!(first(&on, &sdr), Some((NoteKind::Game, "The game sends SDR".into())));
    assert_eq!(first(&Display::default(), &sdr), None);
    let uncalibrated = Display { calibrated: Some(false), ..on };
    assert_eq!(first(&uncalibrated, &Game::default()).map(|note| note.0), Some(NoteKind::Display));

    assert_eq!(hdr::display_summary(Some(&on)), "HDR on\nPeak brightness: 800 nits\nCalibrated: yes");
    let ours = Game { signal: Some(Signal::Scrgb), made_by: MadeBy::Flatline, reshade: true, ..Default::default() };
    let text = "Game\nOutput: HDR, made by Flatline (Make this game HDR)\nHDR tools: ReShade";
    assert_eq!(hdr::game_summary(Some(&ours)), text);
    assert!(hdr::fix_idle_text(&both).contains("Windows Auto HDR turns it into HDR"));
    assert!(
        hdr::auto_hdr_on("SwapEffectUpgradeEnable=1;AutoHDREnable=2097;") && !hdr::auto_hdr_on("AutoHDREnable=2096;")
    );
    let long = format!("BufferUpgradeOverride={}", "9".repeat(5000));
    assert!(hdr::auto_hdr_forced(&long) && !hdr::auto_hdr_forced("BufferUpgradeOverride=0"));
}

#[test]
fn mod_lists_give_pages_and_warnings() {
    use hdr::{Source, parse_mods};
    let list = "# List\n\
        | Name | Status | Notes |\n|---|:-:|---|\n\
        | Hades II | :white_check_mark: [![x](https://img.shields.io/a)](https://github.com/a/b/releases/download/1/x.zip) | Online ban risk |\n\
        | [Outer Wilds](https://www.nexusmods.com/outerwilds/mods/1) | :construction: | Bannerlord isn't a warning |\n\
        | Someday | :bulb: | |\n\
        ## [Unity Engine](https://github.com/a/b/wiki/Unity)\n\n|Game|Links|\n|---|---|\n\
        |Celeste|[bad](https://github.com.evil.org/x)|\n\
        ## Deprecated\n|Name|\n|-|\n|Old|\n";
    let mods = parse_mods(list, Source::RenoDx, "https://github.com/a/b/wiki/Mods");
    let found: Vec<_> = mods.iter().map(|m| (&*m.name, &*m.group, &*m.link, m.in_progress, &*m.warning)).collect();
    let right = [
        ("Hades II", "", "https://github.com/a/b/wiki/Mods", false, "Online ban risk"),
        ("Outer Wilds", "", "https://www.nexusmods.com/outerwilds/mods/1", true, ""),
        ("Celeste", "Unity Engine", "https://github.com/a/b/wiki/Unity", false, ""),
    ];
    assert_eq!(found, right);
    // Cut off anywhere, it still reads.
    for end in (0..list.len()).filter(|end| list.is_char_boundary(*end)) {
        parse_mods(&list[..end], Source::Luma, "");
    }

    let links = [
        ("https://github.com/a", true),
        ("https://GitHub.com/a", true),
        ("https://owner.github.io/x", true),
        ("https://a.b.github.io/x", false),
        ("http://github.com/a", false),
        ("https://github.com@evil.org/", false),
        ("https://github.com:444/", false),
        ("https://github.com\\@evil.org/", false),
        ("https://notgithub.com/", false),
        ("https://github.com/a b", false),
    ];
    for (link, right) in links {
        assert_eq!(hdr::is_allowed_link(link), right, "{link}");
    }
    assert!(
        hdr::is_download_link("https://github.com/a/x.ADDON64?raw=1") && !hdr::is_download_link("https://github.com/a")
    );
}

#[test]
fn mods_are_matched_by_the_games_names() {
    let list = "|Name|\n|-|\n|Final Fantasy VII Remake|\n|Content Warning|\n|Hades II|\n|The Witcher 3|\n|ABZÛ|\n";
    let mods = hdr::parse_mods(list, hdr::Source::Luma, "");
    let find = |name: &str| hdr::match_mods(&mods, &[name]).first().map(|found| found.name.as_str());
    let cases = [
        ("FINAL FANTASY VII REMAKE Intergrade", Some("Final Fantasy VII Remake")),
        ("witcher3", Some("The Witcher 3")),
        ("Content", None),
        ("Hades", None),
        ("", None),
    ];
    for (name, right) in cases {
        assert_eq!(find(name), right, "{name}");
    }
    let paths: [(&str, &[&str]); 6] = [
        ("D:\\SteamLibrary\\steamapps\\common\\Hades II\\Ship\\Hades2.exe", &["Hades II", "Ship"]),
        ("C:\\XboxGames\\Hades II\\Content\\Hades2.exe", &["Hades II"]),
        ("C:\\Program Files\\WindowsApps\\Maker.Hades_1.0_x64__id\\a.exe", &["Maker.Hades", "Maker.Hades_1.0_x64__id"]),
        ("D:/Games/Celeste/Celeste.exe", &["Celeste"]),
        ("game.exe", &[]),
        ("", &[]),
    ];
    for (path, right) in paths {
        assert_eq!(hdr::game_names_from_path(path), right, "{path}");
    }
    let engine = |exe: &str, beside: &[&str]| hdr::Engine::detect(exe, beside).map(hdr::Engine::name);
    assert_eq!(engine("Celeste.exe", &["Celeste_Data"]), Some("Unity"));
    assert_eq!(engine("Hades-Win64-Shipping.exe", &["x"]), Some("Unreal"));
    assert_eq!(engine("Hades.exe", &["Celeste_Data"]), None);
}

#[test]
fn presets_become_flatlines_own_settings() {
    let import = |text: &str| reshade_preset::import(text.as_bytes());
    let none = import("Techniques=Bloom@Bloom.fx\n[Bloom.fx]\nx=1\n");
    assert!(none.effect.is_none() && none.change.is_none() && none.note.contains("nothing to import"));

    let sdr = import(
        "Techniques=AdvancedAutoHDR@AdvancedAutoHDR.fx\r\n[AdvancedAutoHDR.fx]\r\nAUTO_HDR_METHOD=6\r\n\
         AUTO_HDR_MAX_NITS=750.4,1\r\nSHADOW_TUNING=1.2\r\nIN_COLOR_SPACE=2\r\n",
    );
    assert_eq!((sdr.effect, sdr.effect_on, sdr.note.as_str()), (Some(Effect::AdvancedAutoHdr), true, ""));
    let right = Change::Sdr { peak: 750, srgb: false, highlights: Highlights::BrightColors, limit: None };
    assert_eq!((sdr.change, sdr.skipped), (Some(right), vec!["Shadow"]));

    let hdr = import("[RenoFXHDRToolkit.fx]\nINPUT_TRANSFER=5\nTONEMAP_PEAK_NITS=800\nGAME_BRIGHTNESS_NITS=120\n");
    let right =
        Change::Hdr { fix: true, black_floor: true, tonemap: true, peak: Some(800), brightness: 120, game_peak: None };
    assert_eq!((hdr.effect, hdr.effect_on, hdr.change), (Some(Effect::RenoFx), false, Some(right)));
    assert!(hdr.note.contains("off in this preset"));
    let mut rule = Rule { hdr_game_peak: 1000, sdr_hdr: true, ..Rule::default() };
    right.apply(&mut rule);
    assert_eq!((rule.hdr_fix, rule.hdr_peak, rule.hdr_brightness, rule.hdr_game_peak), (true, 800, 120, 1000));
    assert!(rule.sdr_hdr, "the other section stays");

    // What no slider can write is left at the effect's default.
    for value in ["nan", "inf", "-inf", "1e999", "0x10", "--5", "", &"9".repeat(100_000)] {
        let text = format!("[AdvancedAutoHDR.fx]\nAUTO_HDR_METHOD=1\nAUTO_HDR_MAX_NITS={value}\n");
        assert!(matches!(import(&text).change, Some(Change::Sdr { peak: 200..=10_000, .. })), "{value:.9}");
    }
    reshade_preset::import(&[0xFF, 0xFE, b'[', 0, b'=', 0xC3]);
}

#[test]
fn the_shaders_get_values_the_display_can_show() {
    assert_eq!(
        [(0, 1.0), (800, 1.5), (20_000, 1.0)].map(|(p, gain)| hdr_fix::source_nits(p, gain)),
        [1e4, 1200.0, 1e4]
    );
    assert_eq!(
        [(1000.0, 800.0), (800.0, 800.0), (800.0, 0.0)].map(|(s, t)| hdr_fix::needs_fit(s, t)),
        [true, false, false]
    );
    assert_eq!(
        [(0, 1000), (0, 300), (600, 100), (50, 1000)].map(|(c, d)| sdr_hdr::peak_for(c, d)),
        [500, 300, 200, 200]
    );
    assert_eq!(sdr_hdr::budget_nits(true, 0.0, 100.0, 1000.0), 400.0);
    assert_eq!(
        [sdr_hdr::budget_nits(true, 90.0, 100.0, 1.0), sdr_hdr::budget_nits(false, 9.0, 9.0, 9.0)],
        [100.0, 0.0]
    );
}

#[test]
fn the_nvidia_driver_paces_only_where_it_can() {
    use driver_pacing::{Request, Situation, State, request};
    assert_eq!(request(true, true, 60.0, None), Request::On);
    assert_eq!(request(true, true, 60.0, Some(true)), Request::LeaveAlone);
    assert_eq!([request(false, true, 60.0, Some(true)), request(true, true, 0.0, None)], [Request::Off; 2]);
    let works = Situation {
        flatline_paces: true,
        low_latency: true,
        nvidia: true,
        game64: true,
        present_api: 12,
        ..Default::default()
    };
    assert!(works.offered() && !Situation { present_api: 9, ..works }.offered());
    assert!(!Situation { reflex: Some(true), ..works }.offered());
    // On already: it can be turned off without a game.
    assert!(Situation { setting_on: true, low_latency: true, nvidia: true, ..Default::default() }.offered());
    assert!(State::ALL.iter().all(|state| state.text().is_none() == (*state == State::Off)));
}
