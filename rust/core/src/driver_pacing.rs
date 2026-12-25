//! Low latency pacing by the NVIDIA driver: it takes the cap over from Flatline's timer and holds the game just long
//! enough that its frames don't wait in line for the GPU. Only for 64-bit DirectX 11 and 12 games. One that has NVIDIA
//! Reflex is left alone: it knows where the game reads input.

/// What the app asks the limiter DLL for. The numbers are part of the block they share.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum Request {
    /// Flatline paces. If the DLL turned the driver's mode on, it turns it off again.
    Off = 0,
    On = 1,
    /// The game has its own Reflex: don't touch the driver's mode at all.
    LeaveAlone = 2,
}

/// `cap_fps`: the live cap, 0: none. `reflex`: whether the game has it. While its files are still being read (None) that
/// counts as no: the DLL also asks the driver before it turns anything on.
pub fn request(setting_on: bool, low_latency: bool, cap_fps: f64, reflex: Option<bool>) -> Request {
    if !setting_on || !low_latency || cap_fps <= 0.0 {
        Request::Off
    } else if reflex == Some(true) {
        Request::LeaveAlone
    } else {
        Request::On
    }
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Situation {
    pub setting_on: bool,
    /// A cap is on and Flatline's own limiter applies it.
    pub flatline_paces: bool,
    pub low_latency: bool,
    /// An NVIDIA driver answered.
    pub nvidia: bool,
    /// The game is a 64-bit program.
    pub game64: bool,
    /// What the limiter DLL saw the game present with: 11 or 12 for DirectX 11 and 12; 0: not known.
    pub present_api: u32,
    pub reflex: Option<bool>,
}

impl Situation {
    /// Whether the Overview offers the setting: only where it can work, or where it is on, so it can be turned off
    /// without starting a game.
    pub fn offered(&self) -> bool {
        let works = self.flatline_paces
            && self.game64
            && matches!(self.present_api, 11 | 12)
            && self.reflex != Some(true);
        self.low_latency && self.nvidia && (self.setting_on || works)
    }
}

/// What the DLL is doing, by its number in the shared block.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(i32)]
pub enum State {
    Off = 0,
    Active = 1,
    /// NvAPI didn't start.
    NotNvidia = 2,
    NotSupported = 3,
    GameReflex = 4,
    /// The driver refused the setting.
    Failed = 5,
}

impl State {
    pub const ALL: [Self; 6] =
        [State::Off, State::Active, State::NotNvidia, State::NotSupported, State::GameReflex, State::Failed];

    /// For the limiter's tooltip and the report.
    pub const fn text(self) -> Option<&'static str> {
        Some(match self {
            State::Off => return None,
            State::Active => "The NVIDIA driver paces this game.",
            State::NotNvidia => "NVIDIA driver pacing needs an NVIDIA graphics card, so Flatline paces.",
            State::NotSupported => "NVIDIA driver pacing needs a 64-bit DirectX 11 or 12 game, so Flatline paces.",
            State::GameReflex => {
                "This game uses NVIDIA Reflex itself, so Flatline leaves the driver alone and paces."
            }
            State::Failed => "The NVIDIA driver turned down its pacing for this game, so Flatline paces.",
        })
    }
}
