#include "pacer/nv_sleep_nvapi.h"

#include <d3d9.h>
#include <d3d11.h>
#include <d3d12.h>
#include <nvapi.h>

namespace flatline::nvsleep::nvapi {

bool Ready() {
    static int ready = 0;   // 0 not tried, 1 ready, -1 no NVIDIA driver.
    if (ready == 0) ready = NvAPI_Initialize() == NVAPI_OK ? 1 : -1;
    return ready == 1;
}

bool SetMode(IUnknown* device, bool on, uint32_t intervalUs) {
    NV_SET_SLEEP_MODE_PARAMS params{};
    params.version = NV_SET_SLEEP_MODE_PARAMS_VER;
    params.bLowLatencyMode = on ? 1 : 0;
    params.bLowLatencyBoost = 0;   // No forced max clocks: power and heat stay as they were.
    params.minimumIntervalUs = on ? intervalUs : 0;
    return NvAPI_D3D_SetSleepMode(device, &params) == NVAPI_OK;
}

bool GameSleeps(IUnknown* device) {
    NV_GET_SLEEP_STATUS_PARAMS status{};
    status.version = NV_GET_SLEEP_STATUS_PARAMS_VER;
    if (NvAPI_D3D_GetSleepStatus(device, &status) != NVAPI_OK) return false;
    return status.bUseGameSleep != 0 || status.bLowLatencyMode != 0;
}

void Sleep(IUnknown* device) { NvAPI_D3D_Sleep(device); }

} // namespace flatline::nvsleep::nvapi
