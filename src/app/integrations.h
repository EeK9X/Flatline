#pragma once

#include <windows.h>
#include <string>

#include "../core/adapter_telemetry.h"

namespace spikebuster {

using TelemetryValues = core::AdapterTelemetry;

enum class MpoPolicy { Enabled, Disabled, Unknown };
struct MpoSetting {
    MpoPolicy policy = MpoPolicy::Unknown;
    std::wstring offSetting;   // The registry setting that turns it off (core::MpoOffSetting).
};
MpoSetting ReadMpoPolicy();

// Reads a deliberately exposed, per-user adapter record. The record must identify
// the active process by PID and is ignored when stale or malformed.
TelemetryValues ReadAdapterTelemetry(DWORD processId);

std::wstring JsonEscape(const std::wstring& value);

} // namespace spikebuster
