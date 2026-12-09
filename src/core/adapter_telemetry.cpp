#include "adapter_telemetry.h"

#include "text.h"

#include <sstream>

namespace spikebuster::core {

bool IsAdapterRecordFresh(double ageSeconds) {
    // Allow small negative ages: file times and clocks can disagree slightly.
    return ageSeconds <= kAdapterRecordMaxAgeSeconds;
}

AdapterTelemetry ParseAdapterTelemetry(const std::wstring& text, uint32_t processId) {
    AdapterTelemetry result;
    if (!processId) return result;
    std::wistringstream input(text);
    std::wstring line;
    uint32_t recordPid = 0;
    while (std::getline(input, line)) {
        const auto equals = line.find(L'=');
        if (equals == std::wstring::npos) continue;
        const auto key = Lower(Trim(line.substr(0, equals)));
        const auto value = Trim(line.substr(equals + 1));
        try {
            if (key == L"pid") recordPid = static_cast<uint32_t>(std::stoul(value));
            else if (key == L"present") result.presentReported = ParseDimensions(value, result.presentWidth, result.presentHeight);
            else if (key == L"render") result.renderReported = ParseDimensions(value, result.renderWidth, result.renderHeight);
            else if (key == L"output") result.outputReported = ParseDimensions(value, result.outputWidth, result.outputHeight);
            else if (key == L"upscaler") result.upscaler = value;
            else if (key == L"mode") result.upscalerMode = value;
            else if (key == L"presentruntime" || key == L"runtime") result.presentRuntime = value;
            else if (key == L"presentationmodel" || key == L"presentmode") result.presentationModel = value;
            else if (key == L"mpoactive" || key == L"mpo") {
                const auto lower = Lower(value);
                if (lower == L"1" || lower == L"true" || lower == L"yes" || lower == L"active") { result.mpoActive = true; result.mpoReported = true; }
                else if (lower == L"0" || lower == L"false" || lower == L"no" || lower == L"inactive") { result.mpoActive = false; result.mpoReported = true; }
            }
        } catch (...) {}
    }
    if (recordPid != processId) return {};
    return result;
}

} // namespace spikebuster::core
