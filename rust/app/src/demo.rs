//! Made-up measurements for README pictures and tests: `--features demo`, never in a release.

use crate::drs::{Driver, Parts, Profile};
use crate::game::{Game, RenderFrom, WindowMode};
use crate::live::{Around, Live, Measured};
use crate::pacer::{Hooks, State, Status};
use crate::sensors;
use crate::session::LatencyView;
use crate::trace;
use crate::vrr;
use flatline_core::frame_gen::Rates;
use flatline_core::frames::{Analyzer, Frame};
use flatline_core::hdr;
use flatline_core::latency::{Accumulator, Metric, Sample};
use flatline_core::overlays;
use std::sync::Arc;

const FREQUENCY: u64 = 10_000_000;
const PID: u32 = 4242;

/// A minute at a steady 118 fps, with a small wave and three late frames.
fn session() -> Analyzer {
    let mut a = Analyzer::new(FREQUENCY, 48.0);
    a.set_doubling(240.0, 0);
    let (mut qpc, mut seed) = (FREQUENCY, 7u32);
    for i in 0..7000u32 {
        seed = seed.wrapping_mul(1_103_515_245).wrapping_add(12345);
        let noise = f64::from(seed >> 16 & 0xFF) / 255.0 - 0.5;
        let late = matches!(i, 6100 | 6480 | 6790);
        let ms = 8.47 + noise * 0.25 + (f64::from(i) / 60.0).sin() * 0.08 + if late { 5.5 } else { 0.0 };
        qpc += (ms * 10_000.0) as u64;
        a.add(Frame {
            qpc,
            swap_chain: 1,
            present_ms: ms as f32,
            display_ms: ms as f32,
            until_displayed_ms: 14.0,
            flags: 0,
        });
    }
    a
}

pub fn live() -> Live {
    let a = session();
    let mut side = [Accumulator::default(), Accumulator::default()];
    for (i, side) in side.iter_mut().enumerate() {
        let more = i as f64 * 3.1;
        for n in 0..1200 {
            let mut sample = Sample::default();
            (sample.qpc, sample.frame_ms) = (n * 84_700, 8.47);
            for (k, metric) in Metric::ALL.into_iter().enumerate() {
                sample.set(metric, 21.0 + more + k as f64 * 2.3 + (n % 5) as f64 * 0.1);
            }
            side.add(&sample);
        }
    }
    let sides = side.map(|s| s.summary());
    let game = Game {
        pid: PID,
        exe: "SampleRacer.exe".into(),
        path: "C:\\Games\\Sample Racer\\SampleRacer.exe".into(),
        title: "Sample Racer".into(),
        dpi: 144,
        display: (3840, 2160),
        desktop: (3840, 2160),
        client: (3840, 2160),
        hz: 120,
        max_hz: 120,
        mode: WindowMode::Borderless,
        present: Some((3840, 2160)),
        render: Some((2560, 1440)),
        render_from: RenderFrom::Game,
        output: Some((3840, 2160)),
        upscaler: "DLSS 310.4".into(),
        quality: "Quality".into(),
        preset: "K".into(),
        runtime: "DXGI".into(),
        model: "Hardware Composed: Independent Flip".into(),
        mpo: Some(true),
        trace: trace::State::Running,
        ..Game::default()
    };
    let mut out = Live {
        in_front: true,
        measured: Measured {
            pid: PID,
            exe: game.exe.clone(),
            fast: a.recent_stats(0.5),
            recent: a.recent_stats(10.0),
            whole: a.stats(),
            rates: Some(Rates { real_fps: 59.0, shown_fps: 118.0 }),
            graph: Arc::new(a.recent_frames(20.0).copied().collect()),
            frequency: FREQUENCY,
            ..Measured::default()
        },
        latency: LatencyView { live: sides[1], sides, ..LatencyView::default() },
        latency_choice: Some(Metric::Pc),
        others: Around {
            pid: PID,
            findings: overlays::assess(&Default::default()),
            modules_readable: true,
            ..Around::default()
        },
        sensors: sensors::Values {
            gpu_name: "NVIDIA GeForce RTX 5080".into(),
            gpu_temp_c: Some(61),
            gpu_load_pct: Some(87),
            gpu_clock_mhz: Some(2730),
            memory_clock_mhz: Some(1875),
            fan_rpm: Some(1420),
            fan_pct: Some(41),
            vram_used_mb: Some(9830.0),
            vram_total_mb: Some(16303.0),
            power_w: Some(268.0),
            voltage_mv: Some(985.0),
            cpu_load_pct: Some(34),
            cpu_busiest_core_pct: Some(78),
            cpu_clock_mhz: Some(5120),
            cpu_temp_c: Some(63),
            ram_used_gb: Some(18.4),
            ram_total_gb: Some(31.8),
            tick: appkit::sys::ticks(),
            ..sensors::Values::default()
        },
        game_ram_gb: Some(9.7),
        display: Some(hdr::Display {
            hdr_on: true,
            peak_nits: 1015,
            full_frame_nits: 254,
            sdr_white_nits: 200,
            calibrated: Some(true),
        }),
        hdr_game: Some(hdr::Game {
            name: "Sample Racer".into(),
            signal: Some(hdr::Signal::Hdr10),
            ..hdr::Game::default()
        }),
        gsync: Some(vrr::Values { card: "NVIDIA GeForce RTX 5080".into(), ..vrr::Values::default() }),
        fixed_refresh: Some(Ok(vec!["obs64.exe".into()])),
        present_method: Some(Ok(0)),
        game: Some(Arc::new(game)),
        ..Live::default()
    };
    let view = &mut out.limiter;
    view.exe = "SampleRacer.exe".into();
    view.pid = PID;
    view.max_hz = 120.0;
    view.recent_fps = 118.0;
    view.dll_here = true;
    view.driver = Driver::Here("610.47".into());
    view.live = Status {
        state: State::Running,
        pid: PID,
        hooks: Hooks::Ready,
        presents: 7000,
        paced_frames: 7000,
        heartbeat: appkit::sys::ticks(),
        hdr_signal: Some(hdr::Signal::Hdr10),
        ..Status::default()
    };
    view.profile = Some(Profile {
        name: "Sample Racer".into(),
        cap: 0,
        sr_preset: -1,
        rr_preset: -1,
        fg_preset: -1,
        driver_dlss: Parts::default(),
        rtx_hdr: false,
    });
    out
}
