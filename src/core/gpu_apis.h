// The parts of AMD's and Intel's driver interfaces Flatline calls (1.93), and what it does with them.
//
// AMD: ADL (atiadlxx.dll, comes with the AMD driver). Structures follow AMD's public headers (MIT,
// Copyright (c) 2016 - 2022 Advanced Micro Devices, Inc., github.com/GPUOpen-LibrariesAndSDKs/display-library).
// Intel: IGCL (ControlLib.dll, comes with the Intel driver). Flatline's own declarations of the few
// structures it reads; it never writes anything there.
//
// Plain functions behind a table of pointers, so the unit tests run all of this against a made-up driver.
// The app fills the tables from System32 (app/other_gpu_driver.cpp).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/other_gpu.h"

namespace spikebuster::core {

// --- AMD -------------------------------------------------------------------

struct AdlAdapterInfo {
    int size, index;
    char udid[256];
    int bus, device, function, vendorId;
    char adapterName[256], displayName[256];
    int present, exist;
    char driverPath[256], driverPathExt[256], pnp[256];
    int osDisplayIndex;
};
struct AdlDisplayId { int logicalIndex, physicalIndex, logicalAdapter, physicalAdapter; };
struct AdlDisplayInfo {
    AdlDisplayId id;
    int controllerIndex;
    char name[256], manufacturer[256];
    int type, outputType, connector, infoMask, infoValue;
};
struct AdlChillSettings { int hotkey, enable, minFps, maxFps, minLimit, maxLimit, step; };
struct AdlChillChanges { int hotkey, enable, minFps, maxFps; };
struct AdlErrorReason { int boost, antiLag, chill, proVsr; };
static_assert(sizeof(AdlAdapterInfo) == 1572 && sizeof(AdlDisplayInfo) == 552 && sizeof(AdlChillSettings) == 28);

struct AdlApi {
    void* context = nullptr;
    int (*adapterCount)(void*, int*) = nullptr;
    int (*adapterInfo)(void*, AdlAdapterInfo*, int bytes) = nullptr;
    int (*displayInfo)(void*, int adapter, int* count, AdlDisplayInfo**, int forceDetect) = nullptr;
    int (*freeSyncGet)(void*, int adapter, int display, int* current, int* preferred, int* minMicroHz, int* maxMicroHz) = nullptr;
    int (*freeSyncSet)(void*, int adapter, int display, int setting, int rateMicroHz) = nullptr;
    int (*chillCaps)(void*, int adapter, int* supported, int* checkCaps) = nullptr;
    int (*chillGet)(void*, int adapter, AdlChillSettings*) = nullptr;
    int (*chillSet)(void*, int adapter, AdlChillSettings, AdlChillChanges, AdlErrorReason*) = nullptr;
    int (*settingsNotify)(void*, int adapter, int setting, int changed) = nullptr;   // Optional.
    void (*release)(void*) = nullptr;   // Frees what displayInfo allocated.
};

// What Flatline changed, noted before it is changed. One line per change in Data\amd-backup.ini.
struct AmdNote {
    enum class Kind { FreeSync, Chill } kind = Kind::FreeSync;
    std::string card;      // The adapter's lasting id (UDID): indexes can move.
    int display = 0;       // FreeSync only.
    int oldValue = 0;      // FreeSync: use cases it was on for. Chill: 1 when it was on.
    int oldMin = 0, oldMax = 0, ours = 0;   // Chill only.
};
std::string FormatAmdNotes(const std::vector<AmdNote>& notes);
std::vector<AmdNote> ParseAmdNotes(const std::string& text);

OtherGpu ReadAmd(const AdlApi& api);

// The two switches. Every call notes the old value first and changes nothing when the note can't be
// saved. Undoing leaves alone what no longer holds Flatline's value (changed since in AMD Software).
class AmdSwitches {
public:
    // `save` writes the notes (empty text: delete the file) and says whether that worked.
    AmdSwitches(AdlApi api, std::vector<AmdNote> notes, std::function<bool(const std::string&)> save)
        : api_(api), notes_(std::move(notes)), save_(std::move(save)) {}

    // Radeon Chill with both limits at `fps`, on every AMD card that has it.
    bool SetCap(int fps, std::wstring& error);
    bool RestoreCap(std::wstring& error) { return Restore(AmdNote::Kind::Chill, error); }
    // FreeSync off on the display Windows calls `device`. True when it is off now, `changed` when Flatline did it.
    bool FreeSyncOff(const std::wstring& device, bool& changed, std::wstring& error);
    bool RestoreFreeSync(std::wstring& error) { return Restore(AmdNote::Kind::FreeSync, error); }

    const std::vector<AmdNote>& Notes() const { return notes_; }

private:
    bool Restore(AmdNote::Kind kind, std::wstring& error);
    bool Save(std::wstring& error);
    bool WriteChill(int adapter, const AdlChillSettings& from, AdlChillSettings to, AdlErrorReason& reason);

    AdlApi api_;
    std::vector<AmdNote> notes_;
    std::function<bool(const std::string&)> save_;
};

// --- Intel -----------------------------------------------------------------

struct CtlInit {
    uint32_t size; uint8_t version;
    uint32_t appVersion, flags, supportedVersion;
    struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } appId;
};
struct CtlArcMonitor {
    uint32_t size; uint8_t version;
    bool supported;
    float minHz, maxHz;
    uint32_t maxIncreaseUs, maxDecreaseUs;
};
struct CtlArcProfile {
    uint32_t size; uint8_t version;
    int32_t profile;
    float maxHz, minHz;
    uint32_t maxIncreaseUs, maxDecreaseUs;
};
static_assert(sizeof(CtlInit) == 36 && sizeof(CtlArcMonitor) == 24 && sizeof(CtlArcProfile) == 28);

struct CtlApi {
    void* handle = nullptr;
    uint32_t (*devices)(void*, uint32_t*, void**) = nullptr;
    uint32_t (*outputs)(void*, uint32_t*, void**) = nullptr;
    uint32_t (*arcMonitor)(void*, CtlArcMonitor*) = nullptr;
    uint32_t (*arcProfile)(void*, CtlArcProfile*) = nullptr;
};
// `name` comes from Windows; the vendor stays None when the driver lists no card.
OtherGpu ReadIntel(const CtlApi& api, const std::wstring& name);

}  // namespace spikebuster::core
