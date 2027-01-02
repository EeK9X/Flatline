// CPU temperature through the PawnIO driver (issue 96, Experimental, off until the user picks it).
// PawnIO (pawnio.eu) is a signed driver the user installs; Flatline never downloads or installs it. It runs only
// modules its author signed. Flatline hands it one of the two in third_party/pawnio-modules and calls that module's
// read function, nothing else. The modules can also change some processor settings: Flatline has no code that asks
// for it, and a test checks every call made here.
//
// Calls and layouts: PawnIO 2.2.0's pawnio_um.h and PawnIOLib.cpp, and the modules' source at tag 0.2.12.
// Temperature formulas: Linux's k10temp (AMD) and coretemp (Intel). No Windows headers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace spikebuster::core {

enum class CpuSensor { None, Amd, Intel };
// From CPUID. AMD: Zen and later (families 17h to 1Ah, what the module accepts). Intel: with a whole-package sensor.
CpuSensor CpuSensorFor(std::string_view vendor, uint32_t family, bool packageSensor);

// Degrees Celsius, or -1 for a value no working sensor gives.
double AmdCpuCelsius(uint32_t thermTrip, std::string_view cpuName);
double IntelCpuCelsius(uint64_t packageStatus, uint64_t temperatureTarget);

// PawnIO's device (app/pawnio_device.cpp); tests put a stand-in here.
class PawnIoDevice {
public:
    enum class Opened { Yes, Missing, Refused };
    virtual ~PawnIoDevice() = default;
    virtual Opened Open() = 0;
    // True when the call worked and filled all of `out`.
    virtual bool Call(uint32_t code, const void* in, uint32_t inSize, void* out, uint32_t outSize) = 0;
    virtual void Close() = 0;
    // The lock that monitoring tools share for this AMD register ("Access_PCI"); false when another tool keeps it.
    virtual bool LockPci() = 0;
    virtual void UnlockPci() = 0;
};

inline constexpr uint32_t kPawnIoLoad = 0xA1B22084, kPawnIoExecute = 0xA1B22104, kPawnIoVersion = 0xA1B22184;
inline constexpr uint32_t kPawnIoOldest = 0x00020200;   // 2.2.0

enum class PawnIoState { Closed, Reading, NotInstalled, TooOld, UnsupportedCpu, Failed };

class PawnIoCpuTemp {
public:
    // `module`: the signed module for `sensor`, kept by the caller for this object's life.
    PawnIoCpuTemp(PawnIoDevice& device, CpuSensor sensor, std::string_view cpuName, std::string_view module)
        : m_device(device), m_sensor(sensor), m_cpuName(cpuName), m_module(module) {}
    ~PawnIoCpuTemp() { Close(); }
    PawnIoCpuTemp(const PawnIoCpuTemp&) = delete;
    PawnIoCpuTemp& operator=(const PawnIoCpuTemp&) = delete;

    // Opens the driver when needed (after a failure, again every 10 s: the user may just have installed it).
    double Read(uint64_t nowMs);
    // Lets go of the driver. PawnIO itself stays loaded in Windows.
    void Close();
    PawnIoState State() const { return m_state; }

private:
    PawnIoState Connect();
    bool ReadRegister(std::string_view function, uint64_t address, uint64_t& value);
    double Sample();

    PawnIoDevice& m_device;
    CpuSensor m_sensor;
    std::string_view m_cpuName, m_module;
    PawnIoState m_state = PawnIoState::Closed;
    uint64_t m_triedAt = 0, m_goodAt = 0;
    double m_celsius = -1;
};

} // namespace spikebuster::core
