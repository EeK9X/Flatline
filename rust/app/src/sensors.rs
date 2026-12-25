//! Load, temperature, clocks, power and memory for the overlay, from sources that cost next to nothing: NVIDIA's own
//! public queries for the graphics card, Windows' counters for the rest.
//!
//! Power and voltage are read only when asked for: on some drivers these queries stall the driver for a moment, which
//! shows as stutter. CPU temperature is Windows' thermal zone: the real sensor needs a kernel driver.
//!
//! One thread reads once a second, and only what was asked for. It starts with the first request and sleeps without one.

// Each field or variable already names the function's signature.
#![allow(clippy::missing_transmute_annotations)]

use crate::drs;
use crate::win;
use appkit::sys::{Wide, system_proc, ticks};
use std::ffi::c_void;
use std::os::windows::io::AsRawHandle;
use std::ptr::null_mut;
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError};
use std::thread::JoinHandle;
use std::time::Duration;
use windows::Win32::Foundation::{FILETIME, HANDLE};
use windows::Win32::System::LibraryLoader::{GetProcAddress, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExW};
use windows::Win32::System::Performance::*;
use windows::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
use windows::Win32::System::Threading::GetSystemTimes;
use windows::core::{PCWSTR, s, w};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Request {
    /// Temperature, load, clocks, fan and video memory.
    pub gpu: bool,
    pub gpu_power: bool,
    pub gpu_voltage: bool,
    /// Load, clock, temperature and memory.
    pub cpu: bool,
}

impl Request {
    fn any_gpu(self) -> bool {
        self.gpu || self.gpu_power || self.gpu_voltage
    }

    fn any(self) -> bool {
        self.any_gpu() || self.cpu
    }

    /// Asks for something that `before` didn't.
    fn adds_to(self, before: Request) -> bool {
        (self.gpu && !before.gpu)
            || (self.gpu_power && !before.gpu_power)
            || (self.gpu_voltage && !before.gpu_voltage)
            || (self.cpu && !before.cpu)
    }
}

/// None: not asked for, or the card or Windows doesn't say.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Values {
    /// Empty: no NVIDIA card was read.
    pub gpu_name: String,
    /// Why there are no readings of the graphics card.
    pub gpu_error: Option<&'static str>,
    pub gpu_temp_c: Option<i32>,
    pub gpu_load_pct: Option<i32>,
    pub gpu_clock_mhz: Option<i32>,
    pub memory_clock_mhz: Option<i32>,
    pub fan_rpm: Option<i32>,
    /// When the driver gives no speed.
    pub fan_pct: Option<i32>,
    pub vram_used_mb: Option<f64>,
    pub vram_total_mb: Option<f64>,
    pub power_w: Option<f64>,
    pub voltage_mv: Option<f64>,
    pub cpu_load_pct: Option<i32>,
    pub cpu_busiest_core_pct: Option<i32>,
    pub cpu_clock_mhz: Option<i32>,
    pub cpu_temp_c: Option<i32>,
    pub ram_used_gb: Option<f64>,
    pub ram_total_gb: Option<f64>,
    /// When it was read (`appkit::sys::ticks`); 0: nothing yet.
    pub tick: u64,
}

// ---- NVIDIA ----

type Gpu = *mut c_void;

/// NVIDIA's layouts (nvapi.h, nvml.h). NVAPI's version word: the size, and the version from bit 16 up.
mod raw {
    #[repr(C)]
    #[derive(Default)]
    pub struct Thermal {
        pub version: u32,
        pub count: u32,
        /// Controller, lowest, highest, now, what it measures.
        pub sensors: [[i32; 5]; 3],
    }
    pub const THERMAL_V2: u32 = 68 | 2 << 16;
    const _: () = assert!(size_of::<Thermal>() == 68);

    #[repr(C)]
    #[derive(Default)]
    pub struct Load {
        pub version: u32,
        pub flags: u32,
        /// Bit 0: is there; percent.
        pub parts: [[u32; 2]; 8],
    }
    pub const LOAD_V1: u32 = 72 | 1 << 16;
    const _: () = assert!(size_of::<Load>() == 72);

    #[repr(C)]
    #[derive(Default)]
    pub struct Clocks {
        pub version: u32,
        /// 0: the clocks now.
        pub kind: u32,
        /// Bit 0: is there; kHz.
        pub domains: [[u32; 2]; 32],
    }
    pub const CLOCKS_V3: u32 = 264 | 3 << 16;
    const _: () = assert!(size_of::<Clocks>() == 264);

    /// Not in NVIDIA's header; MSI Afterburner and LibreHardwareMonitor read the voltage through it.
    #[repr(C)]
    #[derive(Default)]
    pub struct Voltage {
        pub version: u32,
        pub flags: u32,
        pub reserved: [u32; 8],
        pub microvolts: u32,
        pub reserved_2: [u32; 8],
    }
    pub const VOLTAGE_V1: u32 = 76 | 1 << 16;
    const _: () = assert!(size_of::<Voltage>() == 76);

    /// nvmlMemory_t
    #[repr(C)]
    #[derive(Default)]
    pub struct Memory {
        pub total: u64,
        pub free: u64,
        pub used: u64,
    }

    /// nvmlFanSpeedInfo_v1_t; NVML's version stands from bit 24 up.
    #[repr(C)]
    #[derive(Default)]
    pub struct Fan {
        pub version: u32,
        pub fan: u32,
        pub rpm: u32,
    }
    pub const FAN_V1: u32 = 12 | 1 << 24;
    const _: () = assert!(size_of::<Fan>() == 12);
}

type Ask<T> = Option<unsafe extern "C" fn(Gpu, *mut T) -> i32>;

struct Nvidia {
    gpu: Gpu,
    name: String,
    thermal: Option<unsafe extern "C" fn(Gpu, u32, *mut raw::Thermal) -> i32>,
    load: Ask<raw::Load>,
    clocks: Ask<raw::Clocks>,
    fan: Ask<u32>,
    voltage: Ask<raw::Voltage>,
    nvml: Option<Nvml>,
}

/// nvml.dll, which comes with the driver: video memory, power, and the fan of newer cards.
struct Nvml {
    gpu: Gpu,
    memory: Ask<raw::Memory>,
    power: Ask<u32>,
    fan_count: Ask<u32>,
    fan_rpm: Ask<raw::Fan>,
    fan_percent: Option<unsafe extern "C" fn(Gpu, u32, *mut u32) -> i32>,
}

/// Asks for one number or layout; None when the function is missing or says no.
fn ask<T>(call: Ask<T>, gpu: Gpu, mut out: T) -> Option<T> {
    // SAFETY: the handle comes from the same DLL, and each layout says its size.
    (unsafe { call?(gpu, &mut out) } == 0).then_some(out)
}

impl Nvidia {
    fn open() -> Result<Self, &'static str> {
        Self::with(drs::connect().map_err(|_| "No NVIDIA driver found")?, Nvml::open)
    }

    fn with(query: drs::Query, nvml: impl FnOnce() -> Option<Nvml>) -> Result<Self, &'static str> {
        /// NVIDIA's limit for the list of cards.
        const MOST: usize = 64;
        macro_rules! f {
            ($id:literal as $type:ty) => {
                // SAFETY: the number stands for a function with this signature; null becomes None.
                unsafe { std::mem::transmute::<*const c_void, $type>(query($id)) }
            };
        }
        let list = f!(0xE5AC_921F as Option<unsafe extern "C" fn(*mut [Gpu; MOST], *mut u32) -> i32>);
        let name = f!(0xCEEE_8E9F as Ask<[u8; 64]>);
        let (mut all, mut count) = ([null_mut(); MOST], 0);
        // SAFETY: the list has the length NVIDIA asks for.
        let ok = list.is_some_and(|list| unsafe { list(&mut all, &mut count) } == 0);
        if !ok || count == 0 || all[0].is_null() {
            return Err("No NVIDIA GPU found");
        }
        Ok(Self {
            gpu: all[0],
            name: ask(name, all[0], [0; 64]).map(|name| drs::ascii(&name)).unwrap_or_default(),
            thermal: f!(0xE364_0A56 as Option<unsafe extern "C" fn(Gpu, u32, *mut raw::Thermal) -> i32>),
            load: f!(0x60DE_D2ED as Ask<raw::Load>),
            clocks: f!(0xDCB6_16C3 as Ask<raw::Clocks>),
            fan: f!(0x5F60_8315 as Ask<u32>),
            voltage: f!(0x465F_9BCF as Ask<raw::Voltage>),
            nvml: nvml(),
        })
    }

    fn read(&self, request: Request, v: &mut Values) {
        v.gpu_name.clone_from(&self.name);
        v.gpu_temp_c = self.temperature();
        let load = ask(self.load, self.gpu, raw::Load { version: raw::LOAD_V1, ..Default::default() });
        v.gpu_load_pct = load.and_then(|load| present(load.parts[0]));
        if let Some(clocks) = ask(self.clocks, self.gpu, raw::Clocks { version: raw::CLOCKS_V3, ..Default::default() })
        {
            let mhz = |khz: i32| khz / 1000;
            v.gpu_clock_mhz = present(clocks.domains[0]).map(mhz);
            v.memory_clock_mhz = present(clocks.domains[4]).map(mhz);
        }
        v.fan_rpm = ask(self.fan, self.gpu, 0).map(whole);
        if let Some(nvml) = &self.nvml {
            if v.fan_rpm.is_none() {
                // RTX 30 and newer often don't answer above.
                (v.fan_rpm, v.fan_pct) = nvml.fan();
            }
            if let Some(memory) = ask(nvml.memory, nvml.gpu, raw::Memory::default()) {
                let mb = |bytes: u64| bytes as f64 / (1 << 20) as f64;
                (v.vram_used_mb, v.vram_total_mb) = (Some(mb(memory.used)), Some(mb(memory.total)));
            }
            if request.gpu_power {
                v.power_w = ask(nvml.power, nvml.gpu, 0).map(|milliwatts| f64::from(milliwatts) / 1000.0);
            }
        }
        if request.gpu_voltage {
            let voltage = raw::Voltage { version: raw::VOLTAGE_V1, ..Default::default() };
            let microvolts = ask(self.voltage, self.gpu, voltage).map(|v| v.microvolts).filter(|v| *v > 0);
            v.voltage_mv = microvolts.map(|v| f64::from(v) / 1000.0);
        }
    }

    fn temperature(&self) -> Option<i32> {
        const ALL_SENSORS: u32 = 15;
        const GPU_CORE: i32 = 1;
        let mut thermal = raw::Thermal { version: raw::THERMAL_V2, ..Default::default() };
        // SAFETY: the layout says its size.
        if unsafe { self.thermal?(self.gpu, ALL_SENSORS, &mut thermal) } != 0 {
            return None;
        }
        thermal.sensors.iter().take(thermal.count as usize).find(|s| s[4] == GPU_CORE).map(|s| s[3])
    }
}

fn whole(value: u32) -> i32 {
    i32::try_from(value).unwrap_or(i32::MAX)
}

fn present([flags, value]: [u32; 2]) -> Option<i32> {
    (flags & 1 != 0).then(|| whole(value))
}

impl Nvml {
    fn open() -> Option<Self> {
        // SAFETY: the driver's DLL, from the System folder only; never unloaded, so its functions stay valid. Each
        // type matches the function of that name in nvml.h, and a missing one becomes None.
        unsafe {
            let dll = LoadLibraryExW(w!("nvml.dll"), None, LOAD_LIBRARY_SEARCH_SYSTEM32).ok()?;
            macro_rules! f {
                ($name:literal) => {
                    std::mem::transmute(GetProcAddress(dll, s!($name)))
                };
            }
            let init: Option<unsafe extern "C" fn() -> i32> = f!("nvmlInit_v2");
            let first: Option<unsafe extern "C" fn(u32, *mut Gpu) -> i32> = f!("nvmlDeviceGetHandleByIndex_v2");
            let mut gpu = null_mut();
            if init?() != 0 || first?(0, &mut gpu) != 0 {
                return None;
            }
            Some(Self {
                gpu,
                memory: f!("nvmlDeviceGetMemoryInfo"),
                power: f!("nvmlDeviceGetPowerUsage"),
                fan_count: f!("nvmlDeviceGetNumFans"),
                fan_rpm: f!("nvmlDeviceGetFanSpeedRPM"),
                fan_percent: f!("nvmlDeviceGetFanSpeed_v2"),
            })
        }
    }

    /// The first fan's speed, else the highest percentage of any fan.
    fn fan(&self) -> (Option<i32>, Option<i32>) {
        if let Some(fan) = ask(self.fan_rpm, self.gpu, raw::Fan { version: raw::FAN_V1, ..Default::default() }) {
            return (Some(whole(fan.rpm)), None);
        }
        let Some(percent) = self.fan_percent else { return (None, None) };
        let count = ask(self.fan_count, self.gpu, 1).unwrap_or(1).min(8);
        let one = |fan| {
            let mut value = 0;
            // SAFETY: writes one number.
            (unsafe { percent(self.gpu, fan, &mut value) } == 0).then(|| whole(value))
        };
        (None, (0..count).filter_map(one).max())
    }
}

// ---- CPU and memory ----

/// Windows' performance counters. Loaded on first use: pdh.dll isn't one of the files Windows guards by name.
struct Pdh {
    open: unsafe extern "system" fn(PCWSTR, usize, *mut PDH_HQUERY) -> u32,
    add: unsafe extern "system" fn(PDH_HQUERY, PCWSTR, usize, *mut PDH_HCOUNTER) -> u32,
    collect: unsafe extern "system" fn(PDH_HQUERY) -> u32,
    value: unsafe extern "system" fn(PDH_HCOUNTER, PDH_FMT, *mut u32, *mut PDH_FMT_COUNTERVALUE) -> u32,
    list: unsafe extern "system" fn(PDH_HCOUNTER, PDH_FMT, *mut u32, *mut u32, *mut PDH_FMT_COUNTERVALUE_ITEM_W) -> u32,
    close: unsafe extern "system" fn(PDH_HQUERY) -> u32,
}

impl Pdh {
    fn load() -> Option<Arc<Self>> {
        macro_rules! f {
            ($name:literal) => {{
                let found = system_proc(w!("pdh.dll"), s!($name))?;
                // SAFETY: the documented signature of this function.
                unsafe { std::mem::transmute(found) }
            }};
        }
        Some(Arc::new(Self {
            open: f!("PdhOpenQueryW"),
            add: f!("PdhAddEnglishCounterW"),
            collect: f!("PdhCollectQueryData"),
            value: f!("PdhGetFormattedCounterValue"),
            list: f!("PdhGetFormattedCounterArrayW"),
            close: f!("PdhCloseQuery"),
        }))
    }
}

/// Counters that are read together.
struct Counters<const N: usize> {
    pdh: Arc<Pdh>,
    query: PDH_HQUERY,
    counters: [PDH_HCOUNTER; N],
}

impl<const N: usize> Drop for Counters<N> {
    fn drop(&mut self) {
        // SAFETY: opened in `open`, closed only here.
        unsafe { (self.pdh.close)(self.query) };
    }
}

impl<const N: usize> Counters<N> {
    fn open(pdh: &Arc<Pdh>, paths: [&str; N]) -> Option<Self> {
        let mut query = PDH_HQUERY::default();
        // SAFETY: writes one handle.
        if unsafe { (pdh.open)(PCWSTR::null(), 0, &mut query) } != 0 {
            return None;
        }
        let mut out = Self { pdh: pdh.clone(), query, counters: [PDH_HCOUNTER::default(); N] };
        for (counter, path) in out.counters.iter_mut().zip(paths) {
            // SAFETY: the query is open, and the path outlives the call.
            if unsafe { (pdh.add)(query, Wide::new(path).p(), 0, counter) } != 0 {
                return None;
            }
        }
        Some(out)
    }

    fn collect(&self) -> bool {
        // SAFETY: the query is open.
        unsafe { (self.pdh.collect)(self.query) == 0 }
    }

    fn value(&self, counter: PDH_HCOUNTER) -> Option<f64> {
        let mut value = PDH_FMT_COUNTERVALUE::default();
        // SAFETY: asked for as a double, so that is what the union holds.
        unsafe {
            ((self.pdh.value)(counter, PDH_FMT_DOUBLE, null_mut(), &mut value) == 0)
                .then_some(value.Anonymous.doubleValue)
                .filter(|v| v.is_finite())
        }
    }

    /// The values of a counter with a `*` in its path.
    fn values(&self, counter: PDH_HCOUNTER) -> Vec<f64> {
        let (mut bytes, mut count) = (0, 0);
        // SAFETY: without a buffer it says how many bytes it needs; the second call gets at least that many.
        unsafe {
            let needed = (self.pdh.list)(counter, PDH_FMT_DOUBLE, &mut bytes, &mut count, null_mut());
            if needed != PDH_MORE_DATA || bytes == 0 || bytes > 1 << 20 {
                return Vec::new();
            }
            let room = (bytes as usize).div_ceil(size_of::<PDH_FMT_COUNTERVALUE_ITEM_W>());
            let mut items = vec![PDH_FMT_COUNTERVALUE_ITEM_W::default(); room];
            if (self.pdh.list)(counter, PDH_FMT_DOUBLE, &mut bytes, &mut count, items.as_mut_ptr()) != 0 {
                return Vec::new();
            }
            items.truncate(count as usize);
            items.iter().filter(|i| i.FmtValue.CStatus == 0).map(|i| i.FmtValue.Anonymous.doubleValue).collect()
        }
    }
}

/// SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION: idle, kernel (idle included) and user time come first.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Core {
    idle: i64,
    kernel: i64,
    user: i64,
    rest: [i64; 3],
}
const _: () = assert!(size_of::<Core>() == 48);

/// Time that was idle, and all of it.
#[derive(Clone, Copy, Default)]
struct Times {
    idle: u64,
    total: u64,
}

impl Times {
    /// How busy it was since `before`, 0 to 1. None: no time has passed.
    fn busy_since(self, before: Times) -> Option<f64> {
        let total = self.total.checked_sub(before.total).filter(|t| *t > 0)?;
        let idle = self.idle.saturating_sub(before.idle);
        Some((1.0 - idle as f64 / total as f64).clamp(0.0, 1.0))
    }
}

fn percent(part: f64) -> i32 {
    (part * 100.0).round() as i32
}

/// Most readings compare with the one before, so it starts anew after a pause.
struct Cpu {
    all: Option<Times>,
    cores: Vec<Times>,
    clock: Option<Counters<2>>,
    /// Often the CPU's own sensor; on some boards a fixed value.
    zones: Option<Counters<1>>,
}

impl Cpu {
    fn open() -> Self {
        let pdh = Pdh::load();
        let clock = pdh.as_ref().and_then(|pdh| {
            let of = |name| format!("\\Processor Information(_Total)\\{name}");
            Counters::open(pdh, [&of("% Processor Performance"), &of("Processor Frequency")])
        });
        // The first value needs one to compare with.
        if let Some(clock) = &clock {
            clock.collect();
        }
        let zones = "\\Thermal Zone Information(*)\\High Precision Temperature";
        Self { all: None, cores: Vec::new(), clock, zones: pdh.and_then(|pdh| Counters::open(&pdh, [zones])) }
    }

    fn read(&mut self, v: &mut Values) {
        if let Some(now) = all_cores() {
            v.cpu_load_pct = self.all.replace(now).and_then(|before| now.busy_since(before)).map(percent);
        }
        let cores = each_core();
        if cores.len() == self.cores.len() {
            let busy = cores.iter().zip(&self.cores).filter_map(|(now, before)| now.busy_since(*before));
            v.cpu_busiest_core_pct = busy.reduce(f64::max).map(percent);
        }
        self.cores = cores;
        if let Some(clock) = self.clock.as_ref().filter(|clock| clock.collect()) {
            let [performance, frequency] = clock.counters.map(|counter| clock.value(counter));
            v.cpu_clock_mhz = performance.zip(frequency).and_then(|(p, mhz)| clock_mhz(p, mhz));
        }
        if let Some(zones) = self.zones.as_ref().filter(|zones| zones.collect()) {
            v.cpu_temp_c = zones.counters.first().and_then(|counter| hottest(&zones.values(*counter)));
        }
        if let Some((used, total)) = memory() {
            (v.ram_used_gb, v.ram_total_gb) = (Some(used), Some(total));
        }
    }
}

fn clock_mhz(performance_pct: f64, base_mhz: f64) -> Option<i32> {
    (base_mhz > 0.0).then(|| (base_mhz * performance_pct / 100.0).round() as i32)
}

/// From tenths of a kelvin; what can't be a running CPU is left out.
fn hottest(zones: &[f64]) -> Option<i32> {
    let celsius = zones.iter().map(|t| t / 10.0 - 273.15).filter(|c| *c > 1.0 && *c < 125.0);
    celsius.reduce(f64::max).map(|c| c.round() as i32)
}

fn all_cores() -> Option<Times> {
    let [mut idle, mut kernel, mut user] = [FILETIME::default(); 3];
    // SAFETY: writes three times.
    unsafe { GetSystemTimes(Some(&mut idle), Some(&mut kernel), Some(&mut user)).ok()? };
    // Kernel time includes idle time.
    Some(Times { idle: win::filetime(idle), total: win::filetime(kernel).saturating_add(win::filetime(user)) })
}

fn each_core() -> Vec<Times> {
    type Query = unsafe extern "system" fn(u32, *mut Core, u32, *mut u32) -> i32;
    const PROCESSOR_TIMES: u32 = 8;
    let Some(query) = system_proc(w!("ntdll.dll"), s!("NtQuerySystemInformation")) else { return Vec::new() };
    let mut cores = vec![Core::default(); 256];
    let mut bytes = 0;
    // SAFETY: the function's documented signature; the list and its size in bytes match.
    let status = unsafe {
        let query = std::mem::transmute::<unsafe extern "system" fn() -> isize, Query>(query);
        query(PROCESSOR_TIMES, cores.as_mut_ptr(), size_of_val(&cores[..]) as u32, &mut bytes)
    };
    cores.truncate(if status >= 0 { bytes as usize / size_of::<Core>() } else { 0 });
    let time = |t: i64| u64::try_from(t).unwrap_or(0);
    cores.iter().map(|c| Times { idle: time(c.idle), total: time(c.kernel).saturating_add(time(c.user)) }).collect()
}

/// Used and all, in GB.
fn memory() -> Option<(f64, f64)> {
    let mut m = MEMORYSTATUSEX { dwLength: size_of::<MEMORYSTATUSEX>() as u32, ..Default::default() };
    // SAFETY: the layout says its size.
    unsafe { GlobalMemoryStatusEx(&mut m).ok()? };
    let gb = |bytes: u64| bytes as f64 / (1 << 30) as f64;
    Some((gb(m.ullTotalPhys.saturating_sub(m.ullAvailPhys)), gb(m.ullTotalPhys)))
}

// ---- the thread ----

#[derive(Default)]
struct State {
    request: Request,
    latest: Values,
    stop: bool,
}

#[derive(Default)]
struct Shared {
    state: Mutex<State>,
    wake: Condvar,
}

impl Shared {
    fn lock(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }

    fn run(&self) {
        let mut gpu: Option<Result<Nvidia, &'static str>> = None;
        let mut cpu: Option<Cpu> = None;
        loop {
            if !self.lock().request.any() {
                cpu = None;
                // Looks again for a driver that wasn't there.
                gpu = gpu.filter(Result::is_ok);
            }
            let state = self.lock();
            let state = self.wake.wait_while(state, |s| !s.stop && !s.request.any());
            let state = state.unwrap_or_else(PoisonError::into_inner);
            if state.stop {
                return;
            }
            let request = state.request;
            drop(state);

            let mut v = Values::default();
            if request.any_gpu() {
                match gpu.get_or_insert_with(Nvidia::open) {
                    Ok(gpu) => gpu.read(request, &mut v),
                    Err(e) => v.gpu_error = Some(e),
                }
            }
            if request.cpu {
                cpu.get_or_insert_with(Cpu::open).read(&mut v);
            } else {
                cpu = None;
            }
            v.tick = ticks();

            let mut state = self.lock();
            state.latest = v;
            let second = Duration::from_secs(1);
            let wait = |s: &mut State| !s.stop && !s.request.adds_to(request);
            drop(self.wake.wait_timeout_while(state, second, wait));
        }
    }
}

#[derive(Default)]
pub struct Sensors {
    shared: Arc<Shared>,
    thread: Option<JoinHandle<()>>,
}

impl Sensors {
    /// What to read from now on. The same request again costs nothing.
    pub fn request(&mut self, request: Request) {
        {
            let mut state = self.shared.lock();
            if state.request == request {
                return;
            }
            state.request = request;
        }
        if self.thread.is_none() && request.any() {
            let shared = self.shared.clone();
            self.thread = std::thread::Builder::new().name("sensors".into()).spawn(move || shared.run()).ok();
        }
        self.shared.wake.notify_one();
    }

    pub fn latest(&self) -> Values {
        self.shared.lock().latest.clone()
    }

    /// CPU time the readings have cost, in units of 100 ns.
    pub fn cpu_time(&self) -> u64 {
        self.thread.as_ref().map_or(0, |thread| win::cpu_time(Some(HANDLE(thread.as_raw_handle()))))
    }
}

impl Drop for Sensors {
    fn drop(&mut self) {
        self.shared.lock().stop = true;
        self.shared.wake.notify_one();
        if let Some(thread) = self.thread.take() {
            _ = thread.join();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn list(out: *mut [Gpu; 64], count: *mut u32) -> i32 {
        // SAFETY: the caller's list and number.
        unsafe { ((*out)[0], *count) = (7 as Gpu, 1) };
        0
    }
    unsafe extern "C" fn no_cards(_: *mut [Gpu; 64], count: *mut u32) -> i32 {
        // SAFETY: the caller's number.
        unsafe { *count = 0 };
        0
    }
    unsafe extern "C" fn name(_: Gpu, out: *mut [u8; 64]) -> i32 {
        // SAFETY: the caller's buffer.
        unsafe { (&mut *out)[..4].copy_from_slice(b"Card") };
        0
    }
    unsafe extern "C" fn thermal(gpu: Gpu, which: u32, out: *mut raw::Thermal) -> i32 {
        // SAFETY: the caller's layout.
        let out = unsafe { &mut *out };
        assert_eq!((gpu as usize, which, out.version), (7, 15, 0x2_0044));
        // More sensors than there is room for, the core's second.
        out.count = 9;
        out.sensors = [[0, 0, 0, 90, 2], [0, 0, 0, 61, 1], [0; 5]];
        0
    }
    unsafe extern "C" fn load(_: Gpu, out: *mut raw::Load) -> i32 {
        // SAFETY: the caller's layout.
        let out = unsafe { &mut *out };
        assert_eq!(out.version, 0x1_0048);
        out.parts[0] = [1, 97];
        0
    }
    unsafe extern "C" fn clocks(_: Gpu, out: *mut raw::Clocks) -> i32 {
        // SAFETY: the caller's layout.
        let out = unsafe { &mut *out };
        assert_eq!(out.version, 0x3_0108);
        out.domains[0] = [1, 2_745_000];
        out.domains[4] = [0, 1];
        0
    }
    unsafe extern "C" fn voltage(_: Gpu, out: *mut raw::Voltage) -> i32 {
        // SAFETY: the caller's layout.
        unsafe { (*out).microvolts = 1_050_000 };
        0
    }
    unsafe extern "C" fn query(id: u32) -> *const c_void {
        match id {
            0xE5AC_921F => list as *const c_void,
            0xCEEE_8E9F => name as *const c_void,
            0xE364_0A56 => thermal as *const c_void,
            0x60DE_D2ED => load as *const c_void,
            0xDCB6_16C3 => clocks as *const c_void,
            0x465F_9BCF => voltage as *const c_void,
            _ => std::ptr::null(),
        }
    }
    unsafe extern "C" fn query_empty(id: u32) -> *const c_void {
        if id == 0xE5AC_921F { no_cards as *const c_void } else { std::ptr::null() }
    }
    unsafe extern "C" fn vram(_: Gpu, out: *mut raw::Memory) -> i32 {
        // SAFETY: the caller's layout.
        unsafe { *out = raw::Memory { total: 24 << 30, free: 0, used: 3 << 29 } };
        0
    }
    unsafe extern "C" fn power(_: Gpu, out: *mut u32) -> i32 {
        // SAFETY: the caller's number.
        unsafe { *out = 312_500 };
        0
    }
    unsafe extern "C" fn fans(_: Gpu, out: *mut u32) -> i32 {
        // SAFETY: the caller's number.
        unsafe { *out = u32::MAX };
        0
    }
    unsafe extern "C" fn fan_percent(_: Gpu, fan: u32, out: *mut u32) -> i32 {
        assert!(fan < 8);
        // SAFETY: the caller's number.
        unsafe { *out = 30 + fan };
        if fan == 7 { 3 } else { 0 }
    }

    #[test]
    fn reads_an_nvidia_card() {
        let nvml = || {
            Some(Nvml {
                gpu: null_mut(),
                memory: Some(vram),
                power: Some(power),
                fan_count: Some(fans),
                fan_rpm: None,
                fan_percent: Some(fan_percent),
            })
        };
        let card = Nvidia::with(query, nvml).ok().unwrap();
        let mut v = Values::default();
        card.read(Request { gpu: true, ..Default::default() }, &mut v);
        let expected = Values {
            gpu_name: "Card".into(),
            gpu_temp_c: Some(61),
            gpu_load_pct: Some(97),
            gpu_clock_mhz: Some(2745),
            fan_pct: Some(36),
            vram_used_mb: Some(1536.0),
            vram_total_mb: Some(24576.0),
            ..Default::default()
        };
        assert_eq!(v, expected, "power and voltage only when asked for");
        card.read(Request { gpu: true, gpu_power: true, gpu_voltage: true, cpu: false }, &mut v);
        assert_eq!((v.power_w, v.voltage_mv), (Some(312.5), Some(1050.0)));
        assert_eq!(Nvidia::with(query_empty, || None).err(), Some("No NVIDIA GPU found"));
    }

    #[test]
    fn load_is_what_happened_in_between() {
        let before = Times { idle: 100, total: 1000 };
        assert_eq!(Times { idle: 125, total: 1100 }.busy_since(before).map(percent), Some(75));
        assert_eq!(before.busy_since(before), None);
        assert_eq!(Times::default().busy_since(before), None);
        assert_eq!(Times { idle: 900, total: 1100 }.busy_since(before), Some(0.0));
    }

    #[test]
    fn clock_and_temperature() {
        assert_eq!(clock_mhz(119.05, 4200.0), Some(5000));
        assert_eq!(clock_mhz(100.0, 0.0), None);
        assert_eq!(hottest(&[2732.0, 3131.5, 3001.5, 9000.0]), Some(40));
        assert_eq!(hottest(&[f64::NAN, 0.0]), None);
    }

    #[test]
    fn a_request_starts_the_thread_and_none_lets_it_sleep() {
        let mut sensors = Sensors::default();
        sensors.request(Request::default());
        assert!(sensors.thread.is_none(), "nothing asked, nothing runs");
        assert_eq!((sensors.latest(), sensors.cpu_time()), (Values::default(), 0));
        sensors.request(Request { gpu: true, cpu: true, ..Default::default() });
        let start = std::time::Instant::now();
        while sensors.latest().cpu_load_pct.is_none() && start.elapsed() < Duration::from_secs(20) {
            std::thread::sleep(Duration::from_millis(50));
        }
        let v = sensors.latest();
        println!("{v:?}");
        assert!(v.cpu_load_pct.is_some_and(|p| (0..=100).contains(&p)));
        assert!(v.ram_used_gb < v.ram_total_gb && v.tick != 0);
        assert!(v.gpu_error.is_some() || !v.gpu_name.is_empty());
        sensors.request(Request::default());
        std::thread::sleep(Duration::from_millis(1200));
        let tick = sensors.latest().tick;
        std::thread::sleep(Duration::from_millis(1200));
        assert_eq!(sensors.latest().tick, tick);
    }
}
