#include "reflex_scan.h"

#include "../core/reflex.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>

namespace spikebuster::reflex {
namespace {

std::mutex g_mutex;
std::atomic<unsigned> g_generation{0};
DWORD g_donePid = 0;
bool g_doneFound = false;
bool g_done = false;
// Path -> (size, write time, found): files don't change while a session runs, but updates can.
std::map<std::wstring, std::tuple<uint64_t, uint64_t, bool>> g_cache;

// Searches one mapped view; false in `ok` when the file went away or its disk
// failed while reading. Kept apart: __try can't share a function with C++ objects.
bool SearchView(const void* view, size_t length, bool& ok) {
    __try {
        return core::ContainsReflexStats(static_cast<const uint8_t*>(view), length);
    } __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        ok = false;
        return false;
    }
}

constexpr uint64_t kMaxFileBytes = 4ull << 30;   // Larger files are data, not code.

// Reads one file through a read-only mapping. Returns true when it holds Reflex.
bool ScanFile(const std::wstring& path, unsigned generation) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    FILETIME written{};
    if (!GetFileSizeEx(file, &size) || !GetFileTime(file, nullptr, nullptr, &written) || size.QuadPart < 64 ||
        static_cast<uint64_t>(size.QuadPart) > kMaxFileBytes) {
        CloseHandle(file);
        return false;
    }
    const uint64_t bytes = static_cast<uint64_t>(size.QuadPart);
    const uint64_t stamp = (static_cast<uint64_t>(written.dwHighDateTime) << 32) | written.dwLowDateTime;
    {
        std::lock_guard lock(g_mutex);
        const auto it = g_cache.find(path);
        if (it != g_cache.end() && std::get<0>(it->second) == bytes && std::get<1>(it->second) == stamp) {
            CloseHandle(file);
            return std::get<2>(it->second);
        }
    }
    bool found = false;
    bool complete = true;
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (mapping) {
        // 256 MB views, overlapping by 64 bytes so a name across a boundary is still found.
        constexpr uint64_t kView = 256ull << 20, kOverlap = 64;
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const uint64_t granularity = info.dwAllocationGranularity ? info.dwAllocationGranularity : 65536;
        for (uint64_t offset = 0; offset < bytes && !found;) {
            if (g_generation.load() != generation) { complete = false; break; }
            const uint64_t length = std::min(kView, bytes - offset);
            const void* view = MapViewOfFile(mapping, FILE_MAP_READ, static_cast<DWORD>(offset >> 32), static_cast<DWORD>(offset), static_cast<SIZE_T>(length));
            if (!view) { complete = false; break; }
            found = SearchView(view, static_cast<size_t>(length), complete);
            UnmapViewOfFile(view);
            if (!complete || offset + length >= bytes) break;
            offset = (offset + length - kOverlap) / granularity * granularity;
        }
        CloseHandle(mapping);
    } else {
        complete = false;
    }
    CloseHandle(file);
    if (complete) {
        std::lock_guard lock(g_mutex);
        g_cache[path] = {bytes, stamp, found};
    }
    return found;
}

bool ScanFiles(const std::vector<std::wstring>& files, unsigned generation) {
    for (const auto& path : files) {
        if (g_generation.load() != generation) return false;
        if (ScanFile(path, generation)) return true;
    }
    return false;
}

} // namespace

void StartScan(HWND window, UINT message, DWORD pid, std::vector<std::wstring> files) {
    const unsigned generation = ++g_generation;
    {
        std::lock_guard lock(g_mutex);
        g_done = false;
        g_donePid = 0;
    }
    std::thread([window, message, pid, generation, files = std::move(files)] {
        // Background mode: lowest CPU priority and low disk priority, so a game that
        // is still loading isn't slowed down.
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        const bool found = ScanFiles(files, generation);
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
        if (g_generation.load() != generation) return;
        {
            std::lock_guard lock(g_mutex);
            g_done = true;
            g_donePid = pid;
            g_doneFound = found;
        }
        if (window) PostMessageW(window, message, pid, 0);
    }).detach();
}

bool TakeResult(DWORD pid, bool& found) {
    std::lock_guard lock(g_mutex);
    if (!g_done || g_donePid != pid) return false;
    found = g_doneFound;
    return true;
}

} // namespace spikebuster::reflex
