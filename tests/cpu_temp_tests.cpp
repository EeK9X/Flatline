// CPU temperature read from other tools' shared data (core/cpu_temp.h): data laid out as each tool does.
#include "check.h"

#include "core/cpu_temp.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace spikebuster::core;

namespace {
using Bytes = std::vector<uint8_t>;
constexpr int64_t kNow = 1'798'860'000;

template <typename T> void Put(Bytes& b, size_t at, T value) { std::memcpy(b.data() + at, &value, sizeof(T)); }
void PutText(Bytes& b, size_t at, const std::string& text) { std::memcpy(b.data() + at, text.data(), text.size()); }
bool Near(double a, double b) { return std::abs(a - b) < 0.05; }

Bytes CoreTemp(std::vector<float> temps, bool fahrenheit = false, bool below = false) {
    Bytes b(4260);
    Put<uint32_t>(b, 1024, 100);
    Put<uint32_t>(b, 1536, static_cast<uint32_t>(temps.size()));
    Put<uint32_t>(b, 1540, 1);
    for (size_t i = 0; i < temps.size(); ++i) Put<float>(b, 1544 + i * 4, temps[i]);
    b[2684] = fahrenheit; b[2685] = below;
    return b;
}

struct Reading { uint32_t type; std::string name, unit; double value; };
Bytes HwInfo(const std::vector<Reading>& readings, int64_t polled = kNow, size_t step = 460) {
    constexpr size_t kFirst = 44 + 392;   // After one sensor.
    Bytes b(kFirst + readings.size() * step);
    PutText(b, 0, "HWiS");
    Put<int64_t>(b, 12, polled);
    Put<uint32_t>(b, 32, kFirst); Put<uint32_t>(b, 36, static_cast<uint32_t>(step)); Put<uint32_t>(b, 40, static_cast<uint32_t>(readings.size()));
    for (size_t i = 0; i < readings.size(); ++i) {
        const size_t at = kFirst + i * step;
        Put<uint32_t>(b, at, readings[i].type);
        PutText(b, at + 12, readings[i].name);
        PutText(b, at + 268, readings[i].unit);
        Put<double>(b, at + 284, readings[i].value);
    }
    return b;
}

Bytes Afterburner(const std::vector<std::pair<uint32_t, float>>& entries, const std::string& unit = "\xB0" "C", int64_t time = kNow) {
    Bytes b(32 + entries.size() * 1324);
    PutText(b, 0, "MHAM");   // 'MAHM' as a number, lowest byte first.
    Put<uint32_t>(b, 4, 0x00020000); Put<uint32_t>(b, 8, 32); Put<uint32_t>(b, 12, static_cast<uint32_t>(entries.size()));
    Put<uint32_t>(b, 16, 1324); Put<uint32_t>(b, 20, static_cast<uint32_t>(time));
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t at = 32 + i * 1324;
        PutText(b, at + 260, unit);
        Put<float>(b, at + 1300, entries[i].second);
        Put<uint32_t>(b, at + 1320, entries[i].first);
    }
    return b;
}

Bytes GpuZ(const std::vector<Reading>& sensors) {
    Bytes b(12 + 128 * 1024 + 128 * 540);
    Put<uint32_t>(b, 0, 1);
    for (size_t i = 0; i < sensors.size(); ++i) {
        const size_t at = 12 + 128 * 1024 + i * 540;
        for (size_t c = 0; c < sensors[i].name.size(); ++c) Put<uint16_t>(b, at + c * 2, static_cast<uint8_t>(sensors[i].name[c]));
        for (size_t c = 0; c < sensors[i].unit.size(); ++c) Put<uint16_t>(b, at + 512 + c * 2, static_cast<uint8_t>(sensors[i].unit[c]));
        Put<double>(b, at + 532, sensors[i].value);
    }
    return b;
}
} // namespace

TEST(CoreTempGivesTheHottestCoreInCelsius) {
    auto read = [](const Bytes& b) { return CoreTempCpu(b.data(), b.size()); };
    CHECK(Near(read(CoreTemp({51.0f, 63.5f, 58.0f})), 63.5));
    CHECK(Near(read(CoreTemp({122.0f, 140.0f}, true)), 60));
    CHECK(Near(read(CoreTemp({49.0f, 37.0f}, false, true)), 63));   // Degrees left until 100.
    CHECK_EQ(read(CoreTemp({})), -1.0);
}

TEST(HwInfoPicksTheCpuReading) {
    auto read = [](const Bytes& b) { return HwInfoCpu(b.data(), b.size(), kNow); };
    CHECK(Near(read(HwInfo({{1, "CPU", "\xB0" "C", 40}, {1, "CPU CCD1 (Tdie)", "\xB0" "C", 70}, {1, "CPU (Tctl/Tdie)", "\xB0" "C", 66.2}, {3, "CPU Package", "W", 90}})), 66.2));
    CHECK(Near(read(HwInfo({{1, "Core Max", "\xB0" "C", 71}, {1, "CPU Package", "\xB0" "F", 158}}, kNow, 316)), 70));   // The shorter rows of older versions.
    CHECK_EQ(read(HwInfo({{1, "GPU Temperature", "\xB0" "C", 60}})), -1.0);
    CHECK_EQ(read(HwInfo({{1, "CPU Package", "\xB0" "C", 60}}, kNow - 3600)), -1.0);
    auto over = HwInfo({{1, "CPU Package", "\xB0" "C", 60}});
    PutText(over, 0, "DEAD");   // The free version's 12 hours are over.
    CHECK_EQ(read(over), -1.0);
}

TEST(AfterburnerFindsTheCpuTemperatureSource) {
    auto read = [](const Bytes& b) { return AfterburnerCpu(b.data(), b.size(), kNow); };
    CHECK(Near(read(Afterburner({{0x00, 75.0f}, {0x80, 59.0f}, {0x80, 62.0f}, {0x90, 12.0f}})), 62));
    CHECK(Near(read(Afterburner({{0x80, 140.0f}}, "\xB0" "F")), 60));
    CHECK_EQ(read(Afterburner({{0x80, std::numeric_limits<float>::max()}})), -1.0);   // A sensor with no reading.
    CHECK_EQ(read(Afterburner({{0x00, 75.0f}})), -1.0);
    CHECK_EQ(read(Afterburner({{0x80, 62.0f}}, "\xB0" "C", kNow - 3600)), -1.0);
    auto later = Afterburner({{0x80, 62.0f}});
    Put<uint32_t>(later, 4, 0x00030000);   // A layout Flatline doesn't know.
    CHECK_EQ(read(later), -1.0);
}

TEST(Aida64PrefersThePackage) {
    const std::string cpu = "<sys><id>SCPUCLK</id><label>CPU Clock</label><value>5200</value></sys><temp><id>TCPU</id><label>CPU</label><value>44</value></temp>";
    CHECK(Near(Aida64Cpu(cpu), 44));
    CHECK(Near(Aida64Cpu(cpu + "<temp><id>TCPUPKG</id><label>CPU Package</label><value>61</value></temp>"), 61));
    CHECK_EQ(Aida64Cpu("<temp><id>TCPU</id><label>CPU</label></temp><temp><id>THDD1</id><value>30</value></temp>"), -1.0);
    CHECK_EQ(Aida64Cpu("<temp><id>TCPU</id><value>"), -1.0);
    CHECK_EQ(Aida64Cpu(""), -1.0);
}

TEST(LibreHardwareMonitorReadsTheCpuSensor) {
    const auto sensor = [](const char* name, const char* id, const char* value) {
        return std::string("{\"id\":5,\"Text\":\"") + name + "\",\"Min\":\"30.0 °C\",\"Value\":\"" + value + "\",\"Max\":\"90.0 °C\",\"SensorId\":\"" + id +
               "\",\"Type\":\"Temperature\",\"Children\":[]}";
    };
    const auto pc = [](const std::string& sensors) { return "{\"id\":0,\"Text\":\"Sensor\",\"Children\":[{\"id\":1,\"Text\":\"My \\\"PC\\\"\",\"Children\":[" + sensors + "]}]}"; };
    CHECK(Near(LibreHardwareMonitorCpu(pc(sensor("CCD1 (Tdie)", "/amdcpu/0/temperature/3", "70.0 °C") + "," + sensor("Core (Tctl/Tdie)", "/amdcpu/0/temperature/2", "61.3 °C"))), 61.3));
    CHECK(Near(LibreHardwareMonitorCpu(pc(sensor("CPU Package", "/intelcpu/0/temperature/8", "61,3 °C"))), 61.3));   // A system with decimal commas.
    CHECK(Near(LibreHardwareMonitorCpu(pc(sensor("CPU Package", "/intelcpu/0/temperature/8", "140.0 °F"))), 60));
    CHECK_EQ(LibreHardwareMonitorCpu(pc(sensor("CPU Package", "/intelcpu/0/power/0", "61.3 W"))), -1.0);
    CHECK_EQ(LibreHardwareMonitorCpu(pc(sensor("Core (Tctl/Tdie)", "/amdcpu/0/temperature/2", ""))), -1.0);   // No driver: no value.
    CHECK_EQ(LibreHardwareMonitorCpu("<html>Not found</html>"), -1.0);
    CHECK_EQ(LibreHardwareMonitorCpu(std::string(100000, '{')), -1.0);
}

TEST(GpuZReadsItsCpuSensor) {
    auto read = [](const Bytes& b) { return GpuZCpu(b.data(), b.size()); };
    CHECK(Near(read(GpuZ({{0, "GPU Temperature", "\xB0" "C", 70}, {0, "CPU Temperature", "\xB0" "C", 58}})), 58));
    CHECK_EQ(read(GpuZ({{0, "GPU Temperature", "\xB0" "C", 70}})), -1.0);
}

TEST(AFutureOrBrokenTimeIsNotRecent) {
    for (const int64_t time : {kNow + 3600, std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()}) {
        const auto b = HwInfo({{1, "CPU Package", "\xB0" "C", 60}}, time);
        CHECK_EQ(HwInfoCpu(b.data(), b.size(), kNow), -1.0);
    }
}

TEST(DataThatNeverChangesIsAStoppedTool) {
    FrozenData watch;
    const auto cool = CoreTemp({51.0f}), warm = CoreTemp({52.0f});
    CHECK(!watch.Frozen(cool.data(), cool.size(), 900'000));
    CHECK(!watch.Frozen(cool.data(), cool.size(), 1'190'000));
    CHECK(watch.Frozen(cool.data(), cool.size(), 1'210'000));
    CHECK(!watch.Frozen(warm.data(), warm.size(), 1'211'000));
}

// Cut short or damaged data gives no reading or a plausible one, and never reads outside it.
TEST(DamagedToolDataIsSafe) {
    std::mt19937 random(7);
    const std::vector<Bytes> good{CoreTemp({51.0f, 63.0f}), HwInfo({{1, "CPU Package", "\xB0" "C", 60}}), Afterburner({{0x80, 62.0f}}), GpuZ({{0, "CPU Temperature", "\xB0" "C", 58}})};
    for (int round = 0; round < 4000; ++round) {
        const auto& from = good[static_cast<size_t>(round) % good.size()];
        // A copy of exactly the size given, so a read past it is seen by the memory checks.
        Bytes b(from.begin(), from.begin() + static_cast<std::ptrdiff_t>(round % 3 ? from.size() : random() % from.size()));
        for (int i = 0; i < 4 && !b.empty(); ++i) b[random() % std::min<size_t>(b.size(), 64)] = static_cast<uint8_t>(random());
        const std::string_view text(reinterpret_cast<const char*>(b.data()), b.size());
        for (const double c : {CoreTempCpu(b.data(), b.size()), HwInfoCpu(b.data(), b.size(), kNow), AfterburnerCpu(b.data(), b.size(), kNow),
                               GpuZCpu(b.data(), b.size()), Aida64Cpu(text), LibreHardwareMonitorCpu(text)})
            CHECK(c == -1 || (c > 1 && c < 125));
    }
}
