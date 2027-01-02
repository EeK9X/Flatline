#include "pawnio_device.h"

#include "resource.h"

#include <windows.h>
#include <intrin.h>
#include <sddl.h>

#include <cstring>
#include <optional>
#include <string>

namespace spikebuster::sensors {
namespace {

class Device final : public core::PawnIoDevice {
public:
    ~Device() override { Close(); if (m_pci) CloseHandle(m_pci); }

    Opened Open() override {
        // The name without the DOS link, which PawnIO marks as going away. Only administrators may open it.
        m_handle = CreateFileW(LR"(\\?\GLOBALROOT\Device\PawnIO)", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (m_handle != INVALID_HANDLE_VALUE) return Opened::Yes;
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Opened::Missing : Opened::Refused;
    }

    bool Call(uint32_t code, const void* in, uint32_t inSize, void* out, uint32_t outSize) override {
        DWORD returned = 0;
        return DeviceIoControl(m_handle, code, const_cast<void*>(in), inSize, out, outSize, &returned, nullptr) && returned == outSize;
    }

    void Close() override {
        if (m_handle != INVALID_HANDLE_VALUE) CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
    }

    bool LockPci() override {
        if (!m_pci) {
            // Open to every program, as the monitoring tools that share this lock make it: whoever runs first creates it.
            SECURITY_ATTRIBUTES access{sizeof(access), nullptr, FALSE};
            ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)", SDDL_REVISION_1, &access.lpSecurityDescriptor, nullptr);
            m_pci = CreateMutexW(&access, FALSE, L"Global\\Access_PCI");
            LocalFree(access.lpSecurityDescriptor);
        }
        if (!m_pci) return false;
        const DWORD wait = WaitForSingleObject(m_pci, 50);
        return wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
    }
    void UnlockPci() override { ReleaseMutex(m_pci); }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE, m_pci = nullptr;
};

struct Cpu { core::CpuSensor sensor = core::CpuSensor::None; std::string name; };

Cpu ThisCpu() {
    Cpu cpu;
#if defined(_M_X64) || defined(__x86_64__)
    int r[4]{};
    __cpuid(r, 0);
    const int highest = r[0];
    char vendor[12];
    std::memcpy(vendor, &r[1], 4); std::memcpy(vendor + 4, &r[3], 4); std::memcpy(vendor + 8, &r[2], 4);
    __cpuid(r, 1);
    uint32_t family = static_cast<uint32_t>(r[0]) >> 8 & 0xF;
    if (family == 0xF) family += static_cast<uint32_t>(r[0]) >> 20 & 0xFF;
    bool packageSensor = false;
    if (highest >= 6) { __cpuid(r, 6); packageSensor = (r[0] & 1 << 6) != 0; }
    cpu.sensor = core::CpuSensorFor({vendor, sizeof(vendor)}, family, packageSensor);
    __cpuid(r, static_cast<int>(0x80000000u));
    if (static_cast<uint32_t>(r[0]) >= 0x80000004u) {
        char name[49]{};
        for (uint32_t i = 0; i < 3; ++i) { __cpuid(r, static_cast<int>(0x80000002u + i)); std::memcpy(name + i * 16, r, 16); }
        cpu.name = name;
    }
#endif
    return cpu;
}

// The module is part of Flatline.exe, so nobody can swap a file for it; PawnIO checks its signature too.
std::string_view Module(core::CpuSensor sensor) {
    if (sensor == core::CpuSensor::None) return {};
    HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(sensor == core::CpuSensor::Amd ? IDR_PAWNIO_AMD : IDR_PAWNIO_INTEL), RT_RCDATA);
    HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    const void* data = loaded ? LockResource(loaded) : nullptr;
    return data ? std::string_view{static_cast<const char*>(data), SizeofResource(nullptr, found)} : std::string_view{};
}

Device g_device;
std::optional<core::PawnIoCpuTemp> g_reader;

} // namespace

double ReadPawnIoCpuTemp() {
    static const Cpu cpu = ThisCpu();
    if (!g_reader) g_reader.emplace(g_device, cpu.sensor, cpu.name, Module(cpu.sensor));
    return g_reader->Read(GetTickCount64());
}

core::PawnIoState PawnIoReadingState() { return g_reader ? g_reader->State() : core::PawnIoState::Closed; }

void ClosePawnIo() { if (g_reader) g_reader->Close(); }

} // namespace spikebuster::sensors
