#include "phosphor_status.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace spikebuster::phosphor {
namespace {

constexpr uint32_t kMagic = 0x534F4850;   // "PHOS"

// Phosphor's StatusBlock, layout version 4 (fields are only ever appended).
#pragma pack(push, 4)
struct Block {
    uint32_t magic;
    uint32_t version;
    uint32_t pid;
    uint32_t enabled;
    float gpuMs;
    uint32_t sourceLines;
    uint64_t frames;
    uint32_t sequence;
    char appVersion[12];
    uint32_t filterOn;   // Version 2.
    int32_t mask;
    uint32_t output;
    uint32_t api;        // Version 3.
    uint32_t hdr;        // Version 4: 1 on, 2 on once the game resizes its picture; other values: not made by Phosphor.
};
#pragma pack(pop)
static_assert(offsetof(Block, sequence) == 32 && offsetof(Block, filterOn) == 48 && offsetof(Block, api) == 60 && offsetof(Block, hdr) == 64);

} // namespace

bool StatusReader::Open(DWORD processId) {
    Close();
    if (!processId) return false;
    const std::wstring name = L"Local\\PhosphorStatus-" + std::to_wstring(processId);
    m_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    if (!m_mapping) return false;
    m_view = MapViewOfFile(m_mapping, FILE_MAP_READ, 0, 0, sizeof(Block));
    if (!m_view) { Close(); return false; }
    m_pid = processId;
    if (static_cast<const volatile Block*>(m_view)->magic != kMagic) { Close(); return false; }
    return true;
}

void StatusReader::Close() {
    if (m_view) UnmapViewOfFile(m_view);
    if (m_mapping) CloseHandle(m_mapping);
    m_view = nullptr;
    m_mapping = nullptr;
    m_pid = 0;
}

Status StatusReader::Read() const {
    Status s;
    if (!m_view) return s;
    const auto* shared = static_cast<const volatile Block*>(m_view);
    // A consistent copy: the same even sequence before and after (Phosphor bumps it
    // before and after each write). A few tries; the writer updates once a frame.
    for (int attempt = 0; attempt < 4; ++attempt) {
        const uint32_t before = shared->sequence;
        if (before & 1) { YieldProcessor(); continue; }
        MemoryBarrier();
        Block copy{};
        std::memcpy(&copy, const_cast<const Block*>(shared), sizeof(copy));
        MemoryBarrier();
        if (shared->sequence != before || copy.magic != kMagic) continue;
        s.valid = true;
        s.drawing = copy.enabled != 0;
        s.filterOn = copy.version >= 2 ? copy.filterOn != 0 : s.drawing;
        s.gpuMs = copy.gpuMs;
        s.makesHdr = copy.version >= 4 && (copy.hdr == 1 || copy.hdr == 2);
        copy.appVersion[sizeof(copy.appVersion) - 1] = 0;
        for (const char* c = copy.appVersion; *c; ++c) s.version += static_cast<wchar_t>(static_cast<unsigned char>(*c));
        return s;
    }
    return s;
}

} // namespace spikebuster::phosphor
