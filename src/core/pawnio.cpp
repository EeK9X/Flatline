#include "core/pawnio.h"

#include <array>
#include <cstring>

namespace spikebuster::core {
namespace {
constexpr uint64_t kAmdThermTrip = 0x00059800;      // SMU THM_TCON_CUR_TMP
constexpr uint64_t kIntelPackageStatus = 0x1B1, kIntelTarget = 0x1A2;
constexpr uint64_t kRetryMs = 10000, kKeepMs = 5000;

double Plausible(double celsius) { return celsius >= 1 && celsius <= 125 ? celsius : -1; }
} // namespace

CpuSensor CpuSensorFor(std::string_view vendor, uint32_t family, bool packageSensor) {
    if (vendor == "AuthenticAMD" && family >= 0x17 && family <= 0x1A) return CpuSensor::Amd;
    if (vendor == "GenuineIntel" && packageSensor) return CpuSensor::Intel;
    return CpuSensor::None;
}

double AmdCpuCelsius(uint32_t thermTrip, std::string_view cpuName) {
    double celsius = (thermTrip >> 21) * 0.125;
    // Bit 19 or both of bits 16 and 17: the range that starts at -49.
    if ((thermTrip & 0x80000) || (thermTrip & 0x30000) == 0x30000) celsius -= 49;
    // The first Ryzens report more than the real temperature, by a fixed amount.
    struct Offset { std::string_view name; double degrees; };
    constexpr Offset kOffsets[] = {
        {"AMD Ryzen 5 1600X", 20}, {"AMD Ryzen 7 1700X", 20}, {"AMD Ryzen 7 1800X", 20}, {"AMD Ryzen 7 2700X", 10},
        {"AMD Ryzen Threadripper 19", 27}, {"AMD Ryzen Threadripper 29", 27}};
    for (const auto& offset : kOffsets)
        if (cpuName.find(offset.name) != std::string_view::npos) { celsius -= offset.degrees; break; }
    return Plausible(celsius);
}

double IntelCpuCelsius(uint64_t packageStatus, uint64_t temperatureTarget) {
    const int target = static_cast<int>(temperatureTarget >> 16 & 0xFF), below = static_cast<int>(packageStatus >> 16 & 0x7F);
    return target < 60 || target > 125 ? -1 : Plausible(target - below);
}

PawnIoState PawnIoCpuTemp::Connect() {
    if (m_sensor == CpuSensor::None || m_module.empty()) return PawnIoState::UnsupportedCpu;
    switch (m_device.Open()) {
    case PawnIoDevice::Opened::Missing: return PawnIoState::NotInstalled;
    case PawnIoDevice::Opened::Refused: return PawnIoState::Failed;
    case PawnIoDevice::Opened::Yes: break;
    }
    uint32_t version = 0;
    if (!m_device.Call(kPawnIoVersion, nullptr, 0, &version, sizeof(version)) || version < kPawnIoOldest) {
        m_device.Close();
        return PawnIoState::TooOld;
    }
    if (!m_device.Call(kPawnIoLoad, m_module.data(), static_cast<uint32_t>(m_module.size()), nullptr, 0)) {
        m_device.Close();
        return PawnIoState::Failed;
    }
    return PawnIoState::Reading;
}

bool PawnIoCpuTemp::ReadRegister(std::string_view function, uint64_t address, uint64_t& value) {
    std::array<char, 32 + sizeof(uint64_t)> in{};   // The function's name in 32 bytes, then its one argument.
    std::memcpy(in.data(), function.data(), function.size());
    std::memcpy(in.data() + 32, &address, sizeof(address));
    return m_device.Call(kPawnIoExecute, in.data(), static_cast<uint32_t>(in.size()), &value, sizeof(value));
}

double PawnIoCpuTemp::Sample() {
    uint64_t value = 0, target = 0;
    if (m_sensor == CpuSensor::Intel)
        return ReadRegister("ioctl_read_msr", kIntelPackageStatus, value) && ReadRegister("ioctl_read_msr", kIntelTarget, target)
            ? IntelCpuCelsius(value, target) : -1;
    if (!m_device.LockPci()) return -1;
    const bool ok = ReadRegister("ioctl_read_smn", kAmdThermTrip, value);
    m_device.UnlockPci();
    return ok ? AmdCpuCelsius(static_cast<uint32_t>(value), m_cpuName) : -1;
}

double PawnIoCpuTemp::Read(uint64_t nowMs) {
    if (m_state != PawnIoState::Reading) {
        if (m_state != PawnIoState::Closed && nowMs - m_triedAt < kRetryMs) return -1;
        m_triedAt = m_goodAt = nowMs;
        m_state = Connect();
        if (m_state != PawnIoState::Reading) return -1;
    }
    if (const double celsius = Sample(); celsius > 0) {
        m_goodAt = nowMs;
        return m_celsius = celsius;
    }
    // Another tool can hold the lock for a moment: the last value stands for a few seconds.
    if (nowMs - m_goodAt < kKeepMs) return m_celsius;
    Close();
    m_state = PawnIoState::Failed;
    m_triedAt = nowMs;
    return -1;
}

void PawnIoCpuTemp::Close() {
    if (m_state == PawnIoState::Reading) m_device.Close();
    m_state = PawnIoState::Closed;
    m_celsius = -1;
}

} // namespace spikebuster::core
