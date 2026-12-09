// SpikeBuster core: parsing of the optional per-user adapter telemetry record
// (%LOCALAPPDATA%\SpikeBuster\adapter-telemetry.ini). Pure logic, no file access.
#pragma once

#include <cstdint>
#include <string>

namespace spikebuster::core {

struct AdapterTelemetry {
    int presentWidth{};
    int presentHeight{};
    int renderWidth{};
    int renderHeight{};
    int outputWidth{};
    int outputHeight{};
    std::wstring upscaler;
    std::wstring upscalerMode;
    std::wstring presentRuntime;
    std::wstring presentationModel;
    bool mpoActive{};
    bool mpoReported{};
    bool presentReported{};
    bool renderReported{};
    bool outputReported{};
};

// A record older than this is ignored.
constexpr int kAdapterRecordMaxAgeSeconds = 5;

bool IsAdapterRecordFresh(double ageSeconds);

// Parses the record text. Returns an empty result unless the record's pid
// matches processId (and processId is non-zero).
AdapterTelemetry ParseAdapterTelemetry(const std::wstring& text, uint32_t processId);

} // namespace spikebuster::core
