// CPU temperature through PawnIO (core/pawnio.h), with a stand-in for the driver.
#include "check.h"

#include "core/pawnio.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace spikebuster::core;

namespace {
bool Near(double a, double b) { return std::abs(a - b) < 0.05; }
constexpr uint32_t Smn(double celsius) { return static_cast<uint32_t>(celsius * 8) << 21; }

// Answers as PawnIO 2.2.0 does: nothing runs before a module is loaded, and one connection takes one module.
struct StandIn final : PawnIoDevice {
    Opened opens = Opened::Yes;
    uint32_t version = 0x00020200;
    bool takesModule = true, pciFree = true, answers = true;
    uint32_t smn = Smn(61.5);
    uint64_t packageStatus = 35ull << 16, target = 100ull << 16;

    bool open = false, loaded = false, locked = false;
    int opened = 0, closed = 0;
    std::vector<std::string> functions;
    std::vector<uint64_t> addresses;
    std::string module;

    Opened Open() override {
        CHECK(!open);
        ++opened;
        open = opens == Opened::Yes;
        return opens;
    }
    bool Call(uint32_t code, const void* in, uint32_t inSize, void* out, uint32_t outSize) override {
        CHECK(open);
        if (code == kPawnIoVersion) {
            if (!version || outSize != 4) return false;
            std::memcpy(out, &version, 4);
            return true;
        }
        if (code == kPawnIoLoad) {
            if (loaded || !takesModule) return false;
            module.assign(static_cast<const char*>(in), inSize);
            return loaded = true;
        }
        CHECK_EQ(code, kPawnIoExecute);
        CHECK(loaded);
        CHECK_EQ(inSize, 40u);
        CHECK_EQ(outSize, 8u);
        const char* name = static_cast<const char*>(in);
        CHECK(name[31] == 0);
        functions.emplace_back(name);
        uint64_t address = 0;
        std::memcpy(&address, name + 32, 8);
        addresses.push_back(address);
        if (!answers) return false;
        uint64_t value = 0;
        if (functions.back() == "ioctl_read_smn" && address == 0x59800) { CHECK(locked); value = smn; }
        else if (functions.back() == "ioctl_read_msr" && address == 0x1B1) value = packageStatus;
        else if (functions.back() == "ioctl_read_msr" && address == 0x1A2) value = target;
        else return false;
        std::memcpy(out, &value, 8);
        return true;
    }
    void Close() override { CHECK(open); open = loaded = false; ++closed; }
    bool LockPci() override { CHECK(!locked); return locked = pciFree; }
    void UnlockPci() override { CHECK(locked); locked = false; }
};
} // namespace

TEST(PawnIoKnowsWhichCpusItCanRead) {
    CHECK(CpuSensorFor("AuthenticAMD", 0x17, false) == CpuSensor::Amd);
    CHECK(CpuSensorFor("AuthenticAMD", 0x1A, false) == CpuSensor::Amd);
    CHECK(CpuSensorFor("AuthenticAMD", 0x15, false) == CpuSensor::None);
    CHECK(CpuSensorFor("AuthenticAMD", 0x1B, false) == CpuSensor::None);
    CHECK(CpuSensorFor("GenuineIntel", 6, true) == CpuSensor::Intel);
    CHECK(CpuSensorFor("GenuineIntel", 6, false) == CpuSensor::None);
    CHECK(CpuSensorFor("Other", 0x19, true) == CpuSensor::None);
}

TEST(AmdCpuTemperatureFromItsRegister) {
    CHECK(Near(AmdCpuCelsius(Smn(61.5), "AMD Ryzen 7 9800X3D"), 61.5));
    CHECK(Near(AmdCpuCelsius(Smn(61.5 + 49) | 0x80000, ""), 61.5));
    CHECK(Near(AmdCpuCelsius(Smn(61.5 + 49) | 0x30000, ""), 61.5));
    CHECK(Near(AmdCpuCelsius(Smn(61.5) | 0x10000, ""), 61.5));
    CHECK(Near(AmdCpuCelsius(Smn(75), "AMD Ryzen 7 1800X Eight-Core Processor"), 55));
    CHECK(Near(AmdCpuCelsius(Smn(75), "AMD Ryzen 7 2700X Eight-Core Processor"), 65));
    CHECK(Near(AmdCpuCelsius(Smn(75), "AMD Ryzen Threadripper 2950X 16-Core Processor"), 48));
    CHECK_EQ(AmdCpuCelsius(0, ""), -1);
    CHECK_EQ(AmdCpuCelsius(0xFFFFFFFF, ""), -1);
}

TEST(IntelCpuTemperatureFromItsRegisters) {
    CHECK(Near(IntelCpuCelsius(35ull << 16 | 0x8800FFFF, 100ull << 16), 65));
    CHECK(Near(IntelCpuCelsius(0, 105ull << 16), 105));
    CHECK_EQ(IntelCpuCelsius(35ull << 16, 0), -1);
    CHECK_EQ(IntelCpuCelsius(100ull << 16, 100ull << 16), -1);
}

TEST(PawnIoReadsTheCpuAndNothingElse) {
    StandIn amd;
    {
        PawnIoCpuTemp temp(amd, CpuSensor::Amd, "AMD Ryzen 7 9800X3D", "amd module");
        CHECK(Near(temp.Read(1000), 61.5));
        CHECK(Near(temp.Read(2000), 61.5));
        CHECK(temp.State() == PawnIoState::Reading);
        CHECK_EQ(amd.module, std::string("amd module"));
        CHECK_EQ(amd.opened, 1);
        CHECK(!amd.locked);
    }
    CHECK_EQ(amd.closed, 1);   // Gone with its owner.
    StandIn intel;
    PawnIoCpuTemp temp(intel, CpuSensor::Intel, "", "intel module");
    CHECK(Near(temp.Read(1000), 65));
    // The modules can also write: Flatline asks for these two reads only.
    for (const auto& name : amd.functions) CHECK_EQ(name, std::string("ioctl_read_smn"));
    for (const auto& name : intel.functions) CHECK_EQ(name, std::string("ioctl_read_msr"));
    for (const uint64_t address : amd.addresses) CHECK(address == 0x59800);
    for (const uint64_t address : intel.addresses) CHECK(address == 0x1B1 || address == 0x1A2);
}

TEST(PawnIoLetsGoAtOnceAndComesBack) {
    StandIn device;
    PawnIoCpuTemp temp(device, CpuSensor::Amd, "", "module");
    CHECK(temp.Read(1000) > 0);
    temp.Close();
    CHECK(!device.open);
    CHECK(temp.State() == PawnIoState::Closed);
    temp.Close();                       // Twice is fine.
    CHECK_EQ(device.closed, 1);
    CHECK(temp.Read(1100) > 0);         // Asked again: no 10 s wait after a normal close.
}

TEST(PawnIoMissingOldOrRefusedGivesNoReading) {
    StandIn missing;
    missing.opens = PawnIoDevice::Opened::Missing;
    PawnIoCpuTemp a(missing, CpuSensor::Amd, "", "module");
    CHECK_EQ(a.Read(1000), -1);
    CHECK(a.State() == PawnIoState::NotInstalled);
    CHECK_EQ(a.Read(5000), -1);
    CHECK_EQ(missing.opened, 1);        // Not asked every second.
    missing.opens = PawnIoDevice::Opened::Yes;
    CHECK(a.Read(11000) > 0);           // Installed meanwhile.

    for (const uint32_t version : {0u, 0x00020100u, 0x000201FFu}) {   // 0: a version that doesn't know the question.
        StandIn old;
        old.version = version;
        PawnIoCpuTemp b(old, CpuSensor::Amd, "", "module");
        CHECK_EQ(b.Read(1000), -1);
        CHECK(b.State() == PawnIoState::TooOld);
        CHECK(!old.open);
        CHECK(old.module.empty());      // Nothing is loaded into an old version.
    }

    StandIn refuses;
    refuses.takesModule = false;
    PawnIoCpuTemp c(refuses, CpuSensor::Amd, "", "module");
    CHECK_EQ(c.Read(1000), -1);
    CHECK(c.State() == PawnIoState::Failed);
    CHECK(!refuses.open);

    StandIn unused;
    PawnIoCpuTemp d(unused, CpuSensor::None, "", ""), e(unused, CpuSensor::Amd, "", "");
    CHECK_EQ(d.Read(1000), -1);
    CHECK_EQ(e.Read(1000), -1);
    CHECK(d.State() == PawnIoState::UnsupportedCpu);
    CHECK_EQ(unused.opened, 0);         // The driver isn't even opened.
}

TEST(PawnIoKeepsTheLastValueForAMomentOnly) {
    StandIn device;
    PawnIoCpuTemp temp(device, CpuSensor::Amd, "", "module");
    CHECK(temp.Read(1000) > 0);
    device.pciFree = false;             // Another tool is reading.
    CHECK(Near(temp.Read(3000), 61.5));
    device.pciFree = true;
    device.answers = false;
    CHECK(Near(temp.Read(5000), 61.5));
    CHECK_EQ(temp.Read(6100), -1);
    CHECK(temp.State() == PawnIoState::Failed);
    CHECK(!device.open);
    device.answers = true;
    CHECK(temp.Read(16200) > 0);        // Tried again after 10 s.
}
