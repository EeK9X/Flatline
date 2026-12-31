#include "pacer/nv_sleep.h"
#include "pacer/d3d_device.h"
#include "pacer/motion_dxgi.h"

#include <d3d11.h>
#include <d3d12.h>
#include <nvapi.h>

namespace flatline::nvsleep {

using spikebuster::core::DriverPacingRequest;
using spikebuster::core::DriverPacingState;

namespace {

SRWLOCK g_lock = SRWLOCK_INIT;
void* g_swapChain = nullptr;      // The swap chain the device came from (compared only, not referenced).
IUnknown* g_device = nullptr;     // The game's Direct3D device, referenced unless g_isD3D9.
bool g_isD3D9 = false;
spikebuster::core::DriverCapCheck g_capCheck;
bool g_weEnabled = false;         // Flatline turned the driver's mode on for g_device.
bool g_gameSleeps = false;        // The game itself uses the driver's sleep on g_device: hands off.
bool g_failed = false;            // The driver refused SetSleepMode on g_device.
uint32_t g_appliedUs = 0;         // Interval last sent.
bool g_active = false;

int g_nvapi = 0;                  // 0 not tried, 1 ready, -1 no NVIDIA driver.

bool NvApiReady() {
    if (g_nvapi == 0) g_nvapi = NvAPI_Initialize() == NVAPI_OK ? 1 : -1;
    return g_nvapi == 1;
}

bool SetMode(IUnknown* device, bool on, uint32_t intervalUs) {
    NV_SET_SLEEP_MODE_PARAMS params{};
    params.version = NV_SET_SLEEP_MODE_PARAMS_VER;
    params.bLowLatencyMode = on ? 1 : 0;
    params.bLowLatencyBoost = 0;   // No forced max clocks: power and heat stay as they were.
    params.minimumIntervalUs = on ? intervalUs : 0;
    return NvAPI_D3D_SetSleepMode(device, &params) == NVAPI_OK;
}

// True when the game already drives the driver's sleep (its own Reflex).
bool GameUsesSleep(IUnknown* device) {
    NV_GET_SLEEP_STATUS_PARAMS status{};
    status.version = NV_GET_SLEEP_STATUS_PARAMS_VER;
    if (NvAPI_D3D_GetSleepStatus(device, &status) != NVAPI_OK) return false;
    return status.bUseGameSleep != 0 || status.bLowLatencyMode != 0;
}

void TurnOffLocked() {
    if (g_weEnabled && g_device && g_nvapi == 1) SetMode(g_device, false, 0);
    g_capCheck.Reset();
    g_weEnabled = false;
    g_appliedUs = 0;
    g_active = false;
}

void DropDeviceLocked() {
    if (g_isD3D9) g_device = nullptr;   // It may be gone already, and the driver's mode with it.
    TurnOffLocked();
    if (g_device) g_device->Release();
    g_device = nullptr;
    g_isD3D9 = false;
    g_swapChain = nullptr;
    g_gameSleeps = false;
    g_failed = false;
}

// The swap chain's Direct3D 10 or 11 device, or the Direct3D 12 device of its queue. Referenced.
IUnknown* DeviceOf(IDXGISwapChain* swapChain) {
    IUnknown* device = nullptr;
    if (ID3D11Device* d3d11 = Direct3D11Device(swapChain)) return d3d11;
    if (SUCCEEDED(swapChain->GetDevice(kIidD3D10Device, reinterpret_cast<void**>(&device))) && device) return device;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) || !queue) {
        // Most Direct3D 12 swap chains don't hand out their queue: the last one the game submitted to.
        queue = flatline::motion::LastQueue();
        if (queue) queue->AddRef();
    }
    if (!queue) return nullptr;
    ID3D12Device* dev12 = nullptr;
    queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev12));
    queue->Release();
    return dev12;
}

} // namespace

void NoteSwapChain(IDXGISwapChain* swapChain) {
    if (!swapChain) return;
    AcquireSRWLockExclusive(&g_lock);
    // A swap chain without a usable device yet (a Direct3D 12 game before its first
    // submit is seen) is asked again every 120 frames, not on every frame.
    static uint32_t retry = 0;
    if (swapChain != g_swapChain || (!g_device && ++retry % 120 == 0)) {
        DropDeviceLocked();
        g_device = DeviceOf(swapChain);
        g_swapChain = swapChain;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void NoteDeviceD3D9(IDirect3DDevice9* device) {
    AcquireSRWLockExclusive(&g_lock);
    if (device != g_device) {
        DropDeviceLocked();
        g_device = device;
        g_isD3D9 = device != nullptr;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void ForgetD3D9(IUnknown* device) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_isD3D9 && g_device == device) DropDeviceLocked();
    ReleaseSRWLockExclusive(&g_lock);
}

void Forget() {
    AcquireSRWLockExclusive(&g_lock);
    DropDeviceLocked();
    ReleaseSRWLockExclusive(&g_lock);
}

bool Active() { return g_active; }

bool AfterPresent(DriverPacingRequest request, uint32_t intervalUs, double frameUs, DriverPacingState& state) {
    AcquireSRWLockExclusive(&g_lock);
    bool sleep = false;
    if (request == DriverPacingRequest::LeaveAlone) {
        // The game has its own Reflex: stop calling Sleep. Only a mode Flatline set
        // itself is turned off (the game sets its own again when it changes it).
        TurnOffLocked();
        state = DriverPacingState::GameReflex;
    } else if (request != DriverPacingRequest::On || intervalUs == 0) {
        TurnOffLocked();
        state = DriverPacingState::Off;
    } else {
        if (!g_device) {
            g_active = false;
            state = DriverPacingState::NotSupported;
        } else if (!NvApiReady()) {
            g_active = false;
            state = DriverPacingState::NotNvidia;
        } else if (g_gameSleeps || (!g_weEnabled && GameUsesSleep(g_device))) {
            g_gameSleeps = true;
            g_active = false;
            state = DriverPacingState::GameReflex;
        } else if (g_failed) {
            g_active = false;
            state = DriverPacingState::Failed;
        } else {
            if (!g_weEnabled || intervalUs != g_appliedUs) {
                if (SetMode(g_device, true, intervalUs)) {
                    g_weEnabled = true;
                    g_appliedUs = intervalUs;
                } else if (!g_weEnabled) {
                    g_failed = true;
                }
            }
            if (g_weEnabled && !g_capCheck.OnFrame(frameUs, intervalUs)) {
                TurnOffLocked();
                g_failed = true;
            }
            g_active = g_weEnabled;
            state = g_active ? DriverPacingState::Active : DriverPacingState::Failed;
            sleep = g_active;
        }
    }
    IUnknown* device = sleep ? g_device : nullptr;
    const bool hold = device && !g_isD3D9;
    if (hold) device->AddRef();
    ReleaseSRWLockExclusive(&g_lock);
    // Outside the lock: the driver may wait here for up to a frame.
    if (device) {
        NvAPI_D3D_Sleep(device);
        if (hold) device->Release();
    }
    return sleep;
}

} // namespace flatline::nvsleep
