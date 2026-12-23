// "Stop background RGB and sensor apps" (1.48, Experimental; EXPERIMENTAL.md): the pure rules.
//
// For an app the user picks (iCUE, Armoury Crate...), Flatline sets the app's Windows
// services to Manual and stops them, and turns its Windows startup entries off, the
// same switch as Task Manager's Startup apps. It notes what each was before
// ("exp.bgapps.state"), so Restore puts back exactly that. Nothing is deleted.
// The Windows side is in src/app/background_apps.cpp.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace spikebuster::core {

// The program a command line runs, lower-case file name only:
// "\"C:\\Program Files\\Corsair\\iCUE.exe\" --autorun" -> "icue.exe".
std::wstring ExeFromCommand(const std::wstring& command);

// The app's name (as overlays.h's SensorAppFromProcess) for a service's or startup entry's command line.
std::optional<std::wstring> BackgroundAppFromCommand(const std::wstring& command);

// One change Flatline made, with what it was before.
struct BackgroundChange {
    enum class Kind { Service, Startup } kind = Kind::Service;
    std::wstring app;        // "iCUE"
    std::wstring name;       // Service name, or the startup entry's value name.
    std::wstring where;      // Startup: "HKCU" or "HKLM" (Run) or "HKLM32" (WOW6432Node Run). Empty for services.
    unsigned before = 0;     // Service: its start type (2 automatic, 3 manual, 4 disabled).
                             // Startup: 1 when Task Manager's switch was already on record, else 0.
    std::wstring beforeData; // Startup: the old StartupApproved bytes as hex (empty when there was none).
    bool wasRunning = false; // Service: it was running.
};

// The note, one line in settings.ini: changes end with ';', fields separated by '|'.
// Names holding '|', ';' or a line break can't be noted, so they are never changed.
bool NoteSafe(const std::wstring& field);
std::wstring FormatBackgroundChanges(const std::vector<BackgroundChange>& changes);
std::vector<BackgroundChange> ParseBackgroundChanges(const std::wstring& text);

// Whether undo may change a service or startup entry, by the program it runs: only the apps above, whatever the note says.
bool UndoMayChange(const std::wstring& command);

// Task Manager's StartupApproved value: 12 bytes, the first one 2 (on) or 3 (off).
bool StartupApprovedIsOff(const std::vector<unsigned char>& data);

std::wstring ToHex(const std::vector<unsigned char>& data);
std::vector<unsigned char> FromHex(const std::wstring& hex);

} // namespace spikebuster::core
