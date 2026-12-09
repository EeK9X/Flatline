// Flatline core (1.38): does the running game support NVIDIA Reflex?
//
// Reflex games carry NVIDIA's PCL Stats code (formerly Reflex Stats), which
// NVIDIA requires with every Reflex integration: it reports Reflex's markers to
// ETW (provider {0D216F06-82A6-4D49-BC4F-8F38AE56EFAB}, events "PCLStatsEvent"
// or "ReflexStatsEvent"). Flatline looks for it three ways, cheapest first:
//   1. DLLs the game has loaded: Streamline's Reflex and PCL plug-ins, NVIDIA's
//      Vulkan Reflex layer, Unity's NVIDIA plug-in, and DLSS Frame Generation
//      (which only runs with Reflex on).
//   2. The game's own files: the provider's name and ID inside the exe or its DLLs.
//   3. Reflex markers arriving while the game runs (the strongest sign).
// Games whose files are encrypted can hide (2); (3) still finds them once they run.
// No Windows headers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace spikebuster::core {

enum class ReflexSupport {
    Unknown,   // No game, or the files are still being read.
    Yes,
    No,        // Nothing in the game's DLLs or files, and no markers so far.
};

enum class ReflexSign {
    None,
    Markers,           // Reflex markers seen while the game runs.
    Streamline,        // sl.reflex.dll / sl.pcl.dll
    VulkanLayer,       // NvLowLatencyVk.dll
    UnityPlugin,       // NVUnityPlugin.dll
    FrameGeneration,   // nvngx_dlssg.dll / sl.dlss_g.dll: needs Reflex.
    GameFiles,         // PCL Stats or Reflex Stats inside the game's files.
};

// What the overlay and reports say: "Reflex markers in the game".
const wchar_t* ReflexSignText(ReflexSign sign);

// A loaded DLL that means the game has Reflex. `module` is a file name or full path, any case.
ReflexSign ReflexSignFromModule(const std::wstring& module);
// The first such DLL in a game's module list.
ReflexSign ReflexSignFromModules(const std::vector<std::wstring>& modules);

// True when a file's bytes hold NVIDIA's PCL Stats or Reflex Stats code (its
// TraceLogging provider name, event names or provider ID).
bool ContainsReflexStats(const uint8_t* data, size_t size);

// Which DLLs of a game are worth reading for (2): the game's own, not Windows',
// the driver's or an overlay's. `gameFolder` and `windowsFolder` are lower case
// with a trailing backslash. `module` is a full path, any case.
bool IsGameOwnModule(const std::wstring& module, const std::wstring& gameFolder, const std::wstring& windowsFolder);

// The game's install folder for IsGameOwnModule: the exe's folder, or the folder
// above a "binaries\win64" style folder (Unreal), lower case, trailing backslash.
std::wstring GameInstallFolder(const std::wstring& exePath);

// Combines the signs into one answer. `filesRead`: the file check has finished.
struct ReflexState {
    ReflexSign moduleSign = ReflexSign::None;
    ReflexSign fileSign = ReflexSign::None;   // GameFiles or None.
    bool filesRead = false;
    bool markers = false;

    ReflexSupport Support() const;
    ReflexSign Sign() const;   // The sign Support() rests on (None when No or Unknown).
};

} // namespace spikebuster::core
