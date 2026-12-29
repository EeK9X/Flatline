// Reads the status block Phosphor (EeK's CRT filter, a separate app) keeps in each
// game it filters, so the latency comparison can sort frames into "filter off" and
// "filter on" by itself. Read-only; Flatline never writes to it.
// Format: Phosphor docs/flatline-status.md. Name "Local\PhosphorStatus-<pid>".
#pragma once

#include <windows.h>
#include <string>

namespace spikebuster::phosphor {

struct Status {
    bool valid = false;        // A consistent copy was read.
    bool drawing = false;      // The filter is drawing on this frame (on and the output is supported).
    bool filterOn = false;     // The user's on/off choice.
    float gpuMs = -1;          // Average GPU time of the filter's pass, -1 when unknown.
    bool makesHdr = false;     // Phosphor shows this game in HDR, or is about to (its own HDR switch).
    std::wstring version;      // Phosphor's version, e.g. "0.8.1".
};

// Maps the block for one game. Opening is a single OpenFileMapping call; reading
// is a plain memory copy, so it costs nothing to read on every analyzer tick.
class StatusReader {
public:
    StatusReader() = default;
    StatusReader(const StatusReader&) = delete;
    StatusReader& operator=(const StatusReader&) = delete;
    ~StatusReader() { Close(); }

    bool Open(DWORD processId);   // False when Phosphor isn't running in that game.
    void Close();
    bool IsOpen() const { return m_view != nullptr; }
    DWORD ProcessId() const { return m_pid; }
    Status Read() const;

private:
    HANDLE m_mapping = nullptr;
    const void* m_view = nullptr;
    DWORD m_pid = 0;
};

} // namespace spikebuster::phosphor
