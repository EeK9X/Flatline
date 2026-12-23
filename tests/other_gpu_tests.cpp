// AMD and Intel cards (1.93): the text on the G-SYNC tab, and the AMD switches against a made-up driver.
#include "check.h"

#include "core/gpu_apis.h"
#include "core/other_gpu.h"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

using namespace spikebuster::core;

namespace {

// A made-up AMD driver: one card with two outputs (display 0 on \\.\DISPLAY1, display 1 on \\.\DISPLAY2).
struct FakeAmd {
    bool present = true, chillSupported = true, refuseChill = false, ignoreChill = false, antiLag = false, refuseFreeSync = false, unreadable = false;
    bool secondDisplay = true;
    int freeSync[2] = {4, 6};
    AdlChillSettings chill{0, 0, 60, 120, 30, 300, 1};
    int notified = 0, writes = 0;
    std::string saved;
    bool canSave = true;
} fake;

AdlApi Api() {
    AdlApi api;
    api.adapterCount = [](void*, int* n) { *n = 3; return 0; };
    api.adapterInfo = [](void*, AdlAdapterInfo* list, int bytes) {
        if (bytes < static_cast<int>(3 * sizeof(AdlAdapterInfo))) return -1;
        for (int i = 0; i < 3; ++i) {
            list[i].index = i; list[i].bus = i < 2 ? 3 : 9; list[i].vendorId = i < 2 ? 1002 : 8086; list[i].present = fake.present;
            std::snprintf(list[i].udid, sizeof(list[i].udid), "%s", i < 2 ? "PCI_CARD_A" : "PCI_CARD_B");
            std::snprintf(list[i].adapterName, sizeof(list[i].adapterName), "%s", i < 2 ? "AMD Radeon RX 7900 XTX" : "Other");
            std::snprintf(list[i].displayName, sizeof(list[i].displayName), "%s", i == 0 ? "\\\\.\\DISPLAY1" : "\\\\.\\DISPLAY2");
        }
        return 0;
    };
    api.displayInfo = [](void*, int adapter, int* count, AdlDisplayInfo** list, int) {
        // Like the real one: every display of the card, each naming the output it is on.
        *list = static_cast<AdlDisplayInfo*>(std::calloc(3, sizeof(AdlDisplayInfo)));
        *count = adapter < 2 ? 3 : 0;
        for (int i = 0; i < 3; ++i) { (*list)[i].id.logicalIndex = i; (*list)[i].id.logicalAdapter = i; (*list)[i].infoValue = i < 2 ? 3 : 1; }
        if (!fake.secondDisplay) (*list)[1].infoValue = 0;
        return 0;
    };
    api.release = [](void* p) { std::free(p); };
    api.freeSyncGet = [](void*, int adapter, int display, int* now, int* preferred, int* low, int* high) {
        if (fake.unreadable || adapter != display || display > 1) return -1;
        *now = fake.freeSync[display]; *preferred = 4; *low = 48'000'000; *high = display ? 120'000'000 : 240'000'000;
        return 0;
    };
    api.freeSyncSet = [](void*, int adapter, int display, int value, int) {
        if (fake.refuseFreeSync || adapter != display) return -1;
        ++fake.writes;
        fake.freeSync[display] = value;
        return 0;
    };
    api.chillCaps = [](void*, int, int* supported, int* check) { *supported = fake.chillSupported; *check = 1; return 0; };
    api.chillGet = [](void*, int, AdlChillSettings* s) { if (fake.unreadable) return -1; *s = fake.chill; return 0; };
    api.chillSet = [](void*, int, AdlChillSettings s, AdlChillChanges changes, AdlErrorReason* why) {
        if (fake.refuseChill) { why->antiLag = fake.antiLag; return -1; }
        ++fake.writes;
        if (fake.ignoreChill) return 0;
        if (changes.enable) fake.chill.enable = s.enable;
        if (changes.minFps) fake.chill.minFps = s.minFps;
        if (changes.maxFps) fake.chill.maxFps = s.maxFps;
        return 0;
    };
    api.settingsNotify = [](void*, int, int setting, int) { if (setting == 2) ++fake.notified; return 0; };
    return api;
}

AmdSwitches Switches(const std::string& notes = {}) {
    return AmdSwitches(Api(), ParseAmdNotes(notes), [](const std::string& text) { if (fake.canSave) fake.saved = text; return fake.canSave; });
}

bool ChillIs(int enable, int low, int high) { return fake.chill.enable == enable && fake.chill.minFps == low && fake.chill.maxFps == high; }

}  // namespace

TEST(other_gpu_amd_doubling_range) {
    const auto tv = AmdDoubling(48, 120), fast = AmdDoubling(48, 240), low = AmdDoubling(40, 144);
    CHECK(std::abs(tv.onFps - 51.1) < 0.1 && std::abs(tv.offFps - 58.5) < 0.1);
    CHECK(std::abs(fast.onFps - tv.onFps) < 0.1);
    CHECK(std::abs(low.onFps - 42.1) < 0.1 && std::abs(low.offFps - 47.1) < 0.1);
    CHECK(AmdDoubling(48, 75).onFps == 0);   // No room to show a frame twice.
    CHECK(AmdDoubling(0, 120).onFps == 0);
}

TEST(other_gpu_reads_amd) {
    fake = {};
    const auto gpu = ReadAmd(Api());
    CHECK(gpu.vendor == OtherVendor::Amd && gpu.name == L"AMD Radeon RX 7900 XTX");
    CHECK(gpu.displays.size() == 2 && gpu.displays[0].device == L"\\\\.\\DISPLAY1" && gpu.displays[0].on);
    CHECK(gpu.displays[0].minHz == 48 && gpu.displays[0].maxHz == 240 && gpu.displays[1].maxHz == 120);
    CHECK(!gpu.chillOn && gpu.chillMin == 60 && gpu.chillMax == 120);
    CHECK(fake.writes == 0);
    fake.present = false;
    CHECK(ReadAmd(Api()).vendor == OtherVendor::None);   // The driver of a card that is gone.
    CHECK(ReadAmd({}).vendor == OtherVendor::None);
    fake = {};
}

TEST(other_gpu_texts) {
    fake = {};
    const auto gpu = ReadAmd(Api());
    const auto text = OtherGpuStatus(gpu, 40);
    CHECK(text.find(L"FreeSync on display 1: on, 48 to 240 Hz") != std::wstring::npos);
    CHECK(text.find(L"starts below about 51 FPS and stops above 59 FPS") != std::wstring::npos);
    CHECK(text.find(L"Set 48 in Settings > Display") != std::wstring::npos);
    CHECK(OtherGpuStatus(gpu, 48).find(L"Settings > Display") == std::wstring::npos);
    const auto report = OtherGpuReport(gpu);
    CHECK(report.find(L"FreeSync, display 2: on, 48 to 120 Hz, doubling estimate on 51.1 / off 58.5 FPS") != std::wstring::npos);
    CHECK(report.find(L"Radeon Chill: off, 60 to 120 FPS") != std::wstring::npos);
    OtherGpu none;
    CHECK(OtherGpuReport(none).empty());
    none.vendor = OtherVendor::Amd; none.name = L"AMD Radeon";
    CHECK(OtherGpuStatus(none, 48).find(L"No FreeSync display found") != std::wstring::npos);
    CHECK(OtherGpuReport(none).find(L"Radeon Chill: not read") != std::wstring::npos);
    CHECK(std::wstring(VrrTabLabel(OtherVendor::None)) == L"G-SYNC" && std::wstring(VrrTabLabel(OtherVendor::Amd)) == L"FreeSync");
}

TEST(other_gpu_reads_intel) {
    static int profile;
    profile = 4;
    static int screen, empty, card;
    CtlApi api;
    api.devices = [](void*, uint32_t* n, void** list) -> uint32_t { if (list) list[0] = &card; *n = 1; return 0; };
    api.outputs = [](void*, uint32_t* n, void** list) -> uint32_t { if (list) { list[0] = &empty; list[1] = &screen; } *n = 2; return 0; };
    api.arcMonitor = [](void* output, CtlArcMonitor* m) -> uint32_t {
        if (output == &empty || m->size != 24) return 1;
        m->supported = true; m->minHz = 48; m->maxHz = 165;
        return 0;
    };
    api.arcProfile = [](void*, CtlArcProfile* p) -> uint32_t { if (p->size != 28) return 1; p->profile = profile; return 0; };
    auto gpu = ReadIntel(api, L"Intel(R) Arc(TM) B580 Graphics");
    CHECK(gpu.vendor == OtherVendor::Intel && gpu.displays.size() == 1 && gpu.displays[0].on);
    CHECK(OtherGpuStatus(gpu, 48).find(L"Variable refresh: on, 48 to 165 Hz, Compatible profile") != std::wstring::npos);
    CHECK(OtherGpuStatus(gpu, 48).find(L"doubling") == std::wstring::npos);   // Intel's is not known.
    CHECK(OtherGpuReport(gpu).find(L"Arc Sync, display 1: on, 48 to 165 Hz, profile Compatible") != std::wstring::npos);
    profile = kArcSyncOff;
    gpu = ReadIntel(api, L"x");
    CHECK(gpu.displays[0].supported && !gpu.displays[0].on);
    CHECK(ReadIntel({}, L"x").vendor == OtherVendor::None);
}

TEST(amd_notes_round_trip) {
    const std::vector<AmdNote> notes{{AmdNote::Kind::FreeSync, "CARD", 1, 6}, {AmdNote::Kind::Chill, "CARD", 0, 1, 60, 120, 117}};
    const auto text = FormatAmdNotes(notes);
    CHECK(FormatAmdNotes(ParseAmdNotes(text)) == text);
    CHECK(ParseAmdNotes("").empty());
    CHECK(ParseAmdNotes("chill|CARD|1|60\nfreesync||0|4\nfreesync|CARD|x|4\njunk\n").empty());
    CHECK(ParseAmdNotes("freesync|CARD|0|4\r\n").size() == 1);
}

TEST(amd_cap_sets_and_restores) {
    fake = {};
    auto s = Switches();
    std::wstring error;
    CHECK(s.SetCap(117, error) && error.empty() && ChillIs(1, 117, 117) && fake.notified == 1);
    CHECK(fake.saved == "chill|PCI_CARD_A|0|60|120|117\n");
    CHECK(s.SetCap(117, error) && fake.notified == 1);      // Nothing to write again.
    CHECK(s.SetCap(90, error) && ChillIs(1, 90, 90));
    CHECK(fake.saved == "chill|PCI_CARD_A|0|60|120|90\n");  // The user's values stay noted.
    CHECK(s.RestoreCap(error) && ChillIs(0, 60, 120) && fake.saved.empty());
}

TEST(amd_cap_after_a_crash) {
    fake = {};
    fake.chill = {0, 1, 117, 117, 30, 300, 1};
    std::wstring error;
    CHECK(Switches("chill|PCI_CARD_A|1|70|140|117\n").RestoreCap(error) && ChillIs(1, 70, 140));
    // Changed in AMD Software since: that choice stays.
    fake.chill = {0, 1, 60, 100, 30, 300, 1};
    CHECK(Switches("chill|PCI_CARD_A|0|70|140|117\n").RestoreCap(error) && ChillIs(1, 60, 100) && fake.saved.empty());
    // The driver doesn't answer: the note stays for the next try.
    fake.present = false; fake.saved = "same";
    CHECK(!Switches("chill|PCI_CARD_A|0|70|140|117\n").RestoreCap(error) && !error.empty() && fake.saved == "same");
    fake = {};
    CHECK(Switches("chill|OLD_CARD|0|70|140|117\n").RestoreCap(error) && fake.saved.empty() && fake.writes == 0);
}

TEST(amd_cap_refused) {
    std::wstring error;
    fake = {}; fake.canSave = false;
    CHECK(!Switches().SetCap(117, error) && !error.empty() && fake.writes == 0);   // No note, no change.
    fake = {}; fake.refuseChill = fake.antiLag = true;
    CHECK(!Switches().SetCap(117, error) && error.find(L"Anti-Lag") != std::wstring::npos && fake.saved.empty());
    fake = {}; fake.ignoreChill = true;
    CHECK(!Switches().SetCap(117, error) && !error.empty() && fake.saved.empty());
    fake = {}; fake.chillSupported = false;
    CHECK(!Switches().SetCap(117, error) && fake.writes == 0);
    fake = {};
    CHECK(!Switches().SetCap(400, error) && error.find(L"30 to 300") != std::wstring::npos && fake.writes == 0 && fake.saved.empty());
}

TEST(amd_freesync_off_and_back) {
    fake = {};
    auto s = Switches();
    std::wstring error;
    bool changed = false;
    CHECK(s.FreeSyncOff(L"\\\\.\\DISPLAY2", changed, error) && changed && fake.freeSync[0] == 4 && fake.freeSync[1] == 0);   // Only that display.
    CHECK(fake.saved == "freesync|PCI_CARD_A|1|6\n");
    CHECK(s.RestoreCap(error) && fake.freeSync[1] == 0);      // The other switch's undo leaves it alone.
    CHECK(s.RestoreFreeSync(error) && fake.freeSync[1] == 6 && fake.saved.empty());
    fake.freeSync[1] = 0;
    CHECK(s.FreeSyncOff(L"\\\\.\\DISPLAY2", changed, error) && !changed && fake.saved.empty());   // The user's own choice: nothing to undo.
    CHECK(!s.FreeSyncOff(L"\\\\.\\DISPLAY7", changed, error) && !error.empty());
    fake = {}; fake.canSave = false;
    CHECK(!s.FreeSyncOff(L"\\\\.\\DISPLAY1", changed, error) && fake.freeSync[0] == 4);
    fake = {}; fake.refuseFreeSync = true;
    CHECK(!s.FreeSyncOff(L"\\\\.\\DISPLAY1", changed, error) && fake.saved.empty());
    // Back on already (Windows restarted): nothing is written.
    fake = {};
    CHECK(Switches("freesync|PCI_CARD_A|1|2\n").RestoreFreeSync(error) && fake.writes == 0 && fake.saved.empty());
    // The screen is unplugged: the note waits.
    fake.freeSync[1] = 0; fake.secondDisplay = false;
    CHECK(!Switches("freesync|PCI_CARD_A|1|6\n").RestoreFreeSync(error) && fake.saved == "freesync|PCI_CARD_A|1|6\n");
    fake = {};
}

TEST(amd_restore_keeps_the_note_when_the_driver_cant_be_read) {
    fake = {};
    const std::string both = "chill|PCI_CARD_A|0|60|120|117\nfreesync|PCI_CARD_A|1|6\n";
    fake.freeSync[1] = 0; fake.chill = {0, 1, 117, 117, 30, 300, 1}; fake.unreadable = true;
    auto s = Switches(both);
    std::wstring error;
    CHECK(!s.RestoreCap(error) && !s.RestoreFreeSync(error) && fake.saved == both);
    fake.unreadable = false;
    CHECK(s.RestoreCap(error) && s.RestoreFreeSync(error) && fake.saved.empty() && ChillIs(0, 60, 120) && fake.freeSync[1] == 6);
    fake = {};
}

TEST(amd_freesync_switch_delays) {
    CHECK(FreeSyncSwitchDelay(L"", L"") == 0 && FreeSyncSwitchDelay(L"A", L"A") == 0);
    CHECK(FreeSyncSwitchDelay(L"", L"A") == kFreeSyncOffDelayMs);
    CHECK(FreeSyncSwitchDelay(L"A", L"") == kFreeSyncOnDelayMs);
    CHECK(FreeSyncSwitchDelay(L"A", L"B") == kFreeSyncOffDelayMs);
}
