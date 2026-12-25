//! Flatline's rules and formats. No Windows call here, so tests run it alone, on any system.

#![forbid(unsafe_code)]

pub mod anticheat;
pub mod driver_pacing;
pub mod feedback;
pub mod file;
pub mod frame_gen;
pub mod frames;
pub mod games;
pub mod gsync;
pub mod hdr;
pub mod hdr_fix;
pub mod join;
pub mod keys;
pub mod latency;
pub mod osd;
pub mod other_gpu;
pub mod overlays;
pub mod paths;
pub mod presentation;
pub mod reflex;
pub mod reshade_preset;
pub mod rules;
pub mod sdr_hdr;
pub mod settings;
pub mod switches;
pub mod text;
pub mod trace_loss;
pub mod upscaler;
