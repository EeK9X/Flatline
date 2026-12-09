// "Stop background RGB and sensor apps" (1.48, Experimental): the Windows side. The rules
// and the note format are in src/core/background_apps.h. Runs only when the user clicks.
#pragma once

#include <string>
#include <vector>

#include "../core/background_apps.h"

namespace spikebuster::bgapps {

struct FoundPart {
    core::BackgroundChange::Kind kind{};
    std::wstring name;       // Service name or startup entry name.
    std::wstring where;      // Startup: HKCU, HKLM or HKLM32.
    std::wstring display;    // Service display name, or the entry name.
    bool on = false;         // Service: set to start with Windows (automatic) or running. Startup: on.
};

struct FoundApp {
    std::wstring app;        // "iCUE"
    std::vector<FoundPart> parts;
    bool stoppedByFlatline = false;   // The note has changes for it.
};

// Services and startup entries of the known apps on this PC, with the note's apps first.
std::vector<FoundApp> Find(const std::vector<core::BackgroundChange>& note);

// Sets the app's running or automatic services to Manual and stops them, and turns its startup
// entries off. Adds what each was before to `note`. `summary` gets one line per change.
bool Stop(const FoundApp& app, std::vector<core::BackgroundChange>& note, std::wstring& summary, std::wstring& error);

// Puts back what the note says for `app` (every app when empty) and removes those lines.
bool Restore(const std::wstring& app, std::vector<core::BackgroundChange>& note, std::wstring& summary, std::wstring& error);

} // namespace spikebuster::bgapps
