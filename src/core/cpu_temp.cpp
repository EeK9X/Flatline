#include "cpu_temp.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace spikebuster::core {
namespace {

// Written in the last minute, give or take. The time is the tool's word, so nothing is calculated with it.
bool Recent(int64_t written, int64_t unixNow) { return written >= unixNow - 60 && written <= unixNow + 60; }

// 0 when the value isn't inside the data; no layout here has a 0 that counts.
template <typename T> T At(const uint8_t* data, size_t size, size_t offset) {
    T value{};
    if (offset <= size && sizeof(T) <= size - offset) std::memcpy(&value, data + offset, sizeof(T));
    return value;
}

std::string_view TextAt(const uint8_t* data, size_t size, size_t offset, size_t length) {
    if (offset > size || length > size - offset) return {};
    const auto* text = reinterpret_cast<const char*>(data + offset);
    return {text, static_cast<size_t>(std::find(text, text + length, '\0') - text)};
}

double Plausible(double celsius) { return celsius > 1 && celsius < 125 ? celsius : -1; }   // Also false for NaN.
double Celsius(double value, bool fahrenheit) { return Plausible(fahrenheit ? (value - 32) * 5 / 9 : value); }
bool IsFahrenheit(std::string_view unit) { return !unit.empty() && unit.back() == 'F'; }

// "48.8 °C" or "48,8 °C", with a dot whatever the system's language.
double Number(std::string_view text) {
    double value = 0, place = 0;
    size_t digits = 0;
    for (const char c : text.substr(0, 16)) {
        if (c >= '0' && c <= '9') {
            ++digits;
            if (place > 0) { value += (c - '0') * place; place /= 10; }
            else value = value * 10 + (c - '0');
        } else if ((c == '.' || c == ',') && place == 0 && digits) place = 0.1;
        else if (digits || c != ' ') break;
    }
    return digits ? value : -1;
}

// The reading whose name comes first in `names`.
struct Best {
    size_t rank = SIZE_MAX;
    double celsius = -1;
    template <size_t N> void Offer(const std::string_view (&names)[N], std::string_view name, double value) {
        const size_t at = static_cast<size_t>(std::find(std::begin(names), std::end(names), name) - std::begin(names));
        if (at < N && at < rank && value > 0) { rank = at; celsius = value; }
    }
};

} // namespace

const wchar_t* CpuTempToolName(CpuTempTool tool) {
    switch (tool) {
    case CpuTempTool::CoreTemp: return L"Core Temp";
    case CpuTempTool::HwInfo: return L"HWiNFO";
    case CpuTempTool::Afterburner: return L"MSI Afterburner";
    case CpuTempTool::Aida64: return L"AIDA64";
    case CpuTempTool::LibreHardwareMonitor: return L"Libre Hardware Monitor";
    case CpuTempTool::GpuZ: return L"GPU-Z";
    case CpuTempTool::PawnIo: return L"PawnIO";
    default: return L"";
    }
}

bool FrozenData::Frozen(const uint8_t* data, size_t size, uint64_t nowMs) {
    uint64_t hash = 14695981039346656037ull;   // FNV-1a
    for (size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * 1099511628211ull;
    if (hash != m_hash) { m_hash = hash; m_since = nowMs; }
    return nowMs - m_since > 5 * 60 * 1000;
}

// CoreTempSharedDataEx: load[256], TjMax[128], cores, CPUs, temperature[256], 4 floats, name[100], 2 flags. The hottest core.
double CoreTempCpu(const uint8_t* data, size_t size) {
    constexpr size_t kTjMax = 1024, kCores = 1536, kCpus = 1540, kTemps = 1544, kFahrenheit = 2684, kBelowTjMax = 2685;
    if (size <= kBelowTjMax) return -1;
    const uint32_t cores = At<uint32_t>(data, size, kCores), cpus = At<uint32_t>(data, size, kCpus);
    if (!cores || cores > 256 || !cpus || cpus > 128 || cores * cpus > 256) return -1;
    const bool fahrenheit = data[kFahrenheit] != 0, below = data[kBelowTjMax] != 0;
    double hottest = -1;
    for (uint32_t i = 0; i < cores * cpus; ++i) {
        double value = At<float>(data, size, kTemps + i * 4);
        if (below) {   // Degrees left until TjMax, which is in Celsius.
            if (fahrenheit) value = value * 5 / 9;
            hottest = std::max(hottest, Plausible(At<uint32_t>(data, size, kTjMax + i / cores * 4) - value));
        } else hottest = std::max(hottest, Celsius(value, fahrenheit));
    }
    return hottest;
}

// Header: signature "HWiS" ("DEAD" once the free version's 12 hours are over), version, revision,
// poll time (64-bit), the sensors' offset, size and count, then the readings'.
double HwInfoCpu(const uint8_t* data, size_t size, int64_t unixNow) {
    constexpr uint32_t kSignature = 0x53695748, kTemperature = 1;
    if (At<uint32_t>(data, size, 0) != kSignature || !Recent(At<int64_t>(data, size, 12), unixNow)) return -1;
    const size_t first = At<uint32_t>(data, size, 32), step = At<uint32_t>(data, size, 36), count = At<uint32_t>(data, size, 40);
    if (step < 316) return -1;
    static constexpr std::string_view kNames[]{"CPU Package", "CPU (Tctl/Tdie)", "CPU (Tdie)", "CPU Die (average)", "CPU (Tctl)", "Core Max"};
    Best best;
    for (size_t i = 0, at = first; i < count && at < size && step <= size - at; ++i, at += step)
        if (At<uint32_t>(data, size, at) == kTemperature)
            best.Offer(kNames, TextAt(data, size, at + 12, 128), Celsius(At<double>(data, size, at + 284), IsFahrenheit(TextAt(data, size, at + 268, 16))));
    return best.celsius;
}

// Header: signature "MAHM", version, header size, entries, entry size, time. Entry: 5 texts of 260 (name, unit,
// both translated, format), value, its limits, flags, GPU, source.
double AfterburnerCpu(const uint8_t* data, size_t size, int64_t unixNow) {
    constexpr uint32_t kSignature = 0x4D41484D, kCpuTemperature = 0x80;
    if (At<uint32_t>(data, size, 0) != kSignature || At<uint32_t>(data, size, 4) >> 16 != 2 ||
        !Recent(At<uint32_t>(data, size, 20), unixNow)) return -1;
    const size_t first = At<uint32_t>(data, size, 8), count = At<uint32_t>(data, size, 12), step = At<uint32_t>(data, size, 16);
    if (step < 1324) return -1;
    double hottest = -1;
    for (size_t i = 0, at = first; i < count && at < size && step <= size - at; ++i, at += step)
        if (At<uint32_t>(data, size, at + 1320) == kCpuTemperature)
            hottest = std::max(hottest, Celsius(At<float>(data, size, at + 1300), IsFahrenheit(TextAt(data, size, at + 260, 260))));
    return hottest;
}

// "<temp><id>TCPUPKG</id><label>CPU Package</label><value>61</value></temp>", always in Celsius.
// The package, the diode, then the sensor near the socket.
double Aida64Cpu(std::string_view tags) {
    for (const std::string_view id : {"<id>TCPUPKG</id>", "<id>TCPUDIO</id>", "<id>TCPU</id>"}) {
        const size_t at = tags.find(id);
        if (at == std::string_view::npos) continue;
        const auto entry = tags.substr(at, tags.find("</temp>", at) - at);
        if (const size_t value = entry.find("<value>"); value != std::string_view::npos)
            if (const double celsius = Plausible(Number(entry.substr(value + 7))); celsius > 0) return celsius;
    }
    return -1;
}

// data.json: nested objects; a sensor has "Text", "SensorId" ("/amdcpu/0/temperature/2") and "Value" ("61.3 °C").
double LibreHardwareMonitorCpu(std::string_view json) {
    struct Sensor { std::string text, id, value; };
    static constexpr std::string_view kNames[]{"CPU Package", "Core (Tctl/Tdie)", "Core (Tdie)", "Core (Tctl)", "Core Max"};
    Best best;
    std::vector<Sensor> open;
    std::string key, text;
    bool isValue = false;
    for (size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '{') { if (open.size() >= 64) return -1; open.emplace_back(); isValue = false; }
        else if (c == '}') {
            if (open.empty()) return -1;
            const Sensor& s = open.back();
            const bool cpu = s.id.rfind("/amdcpu/", 0) == 0 || s.id.rfind("/intelcpu/", 0) == 0;
            if (cpu && s.id.find("/temperature/") != std::string::npos) best.Offer(kNames, s.text, Celsius(Number(s.value), IsFahrenheit(s.value)));
            open.pop_back();
            isValue = false;
        } else if (c == ':') isValue = true;
        else if (c == ',') isValue = false;
        else if (c == '"') {
            text.clear();
            for (++i; i < json.size() && json[i] != '"'; ++i) {
                if (json[i] == '\\' && ++i >= json.size()) break;   // An escape: the names and numbers wanted here have none.
                text += json[i];
            }
            if (!isValue) key = text;
            else if (!open.empty()) {
                if (key == "Text") open.back().text = text;
                else if (key == "SensorId") open.back().id = text;
                else if (key == "Value") open.back().value = text;
            }
        }
    }
    return best.celsius;
}

// Header: version 1, busy, last update; 128 pairs of 256-character texts; 128 sensors: name[256], unit[8], digits, value.
// Characters are 2 bytes, and nothing is aligned.
double GpuZCpu(const uint8_t* data, size_t size) {
    constexpr size_t kSensors = 12 + 128 * 1024, kStep = 512 + 16 + 4 + 8;
    if (At<uint32_t>(data, size, 0) != 1) return -1;
    const auto narrow = [&](size_t at, size_t length) {
        std::string text;
        for (size_t i = 0; i < length; ++i) {
            const auto c = At<uint16_t>(data, size, at + i * 2);
            if (!c) break;
            text += c < 128 ? static_cast<char>(c) : '?';
        }
        return text;
    };
    for (size_t i = 0, at = kSensors; i < 128 && at < size && kStep <= size - at; ++i, at += kStep)
        if (narrow(at, 256) == "CPU Temperature") return Celsius(At<double>(data, size, at + 532), IsFahrenheit(narrow(at + 512, 8)));
    return -1;
}

} // namespace spikebuster::core
