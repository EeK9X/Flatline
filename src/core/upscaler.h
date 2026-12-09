// Flatline core: which upscaler a game has loaded, from its module names.
//
// Games load the upscaler's DLL when they use it (DLSS: nvngx_dlss.dll, frame
// generation: nvngx_dlssg.dll, XeSS: libxess*.dll, FSR: amd_fidelityfx_* or
// ffx_fsr*). A loaded DLL means the game can use it; some games keep it loaded
// after it is switched off. No Windows headers.
#pragma once

#include <string>
#include <vector>

namespace spikebuster::core {

struct UpscalerModules {
    std::wstring name;         // "DLSS", "XeSS", "FSR"; empty when none.
    std::wstring modulePath;   // DLL whose version is worth showing.
    bool frameGeneration = false;   // DLSS frame generation (nvngx_dlssg.dll) or FSR frame generation.
    bool rayReconstruction = false; // DLSS ray reconstruction (nvngx_dlssd.dll).
    bool superResolution = false;   // DLSS Super Resolution (nvngx_dlss.dll or the driver's copy).
    std::wstring driverModulePath;  // DLSS Super Resolution loaded from the driver's store (see DriverDlssFeature).
};

// DLSS the NVIDIA driver supplies instead of the game's own file (NVIDIA app
// "DLSS Override" or DLSSX, driver profile settings 0x10E41E01-03). The driver
// keeps these under %ProgramData%\NVIDIA\NGX\models\<feature>\versions\<n>\files\.
enum class DriverDlss { None, SuperResolution, RayReconstruction, FrameGeneration };
DriverDlss DriverDlssFeature(const std::wstring& path);

// Version from the store's folder number ("versions\20317184\" is 310.4.0:
// major << 16 | minor << 8 | patch). Empty when the path has none.
std::wstring DriverDlssFolderVersion(const std::wstring& path);
// The folder number itself (0 when none), for picking the newest.
unsigned DriverDlssFolderNumber(const std::wstring& folderName);

// Bits for the driver override settings read from the game's driver profile.
constexpr int kDriverDlssSr = 1, kDriverDlssRr = 2, kDriverDlssFg = 4;

// `modules` are file names or full paths.
UpscalerModules DetectUpscaler(const std::vector<std::wstring>& modules);

// Quality mode for the overlay: "Quality", "Balanced", "Performance", "Ultra perf",
// "DLAA" (XeSS: "Native AA") for a PacerQuality (core/pacer_protocol.h). Empty when unknown.
std::wstring UpscalerQualityName(int quality, bool dlss);

// DLSS render preset: "K"; 0 and 0xFFFFFE are "Default" (the DLSS file's own
// choice for the mode), 0xFFFFFF "Latest" (NVIDIA app override); empty when unknown.
std::wstring DlssPresetName(int preset);

// Where one DLSS part's preset can come from, best first; -1 when unknown.
struct DlssPresetSource {
    bool used = false;   // The game has this part loaded.
    int applied = -1;    // What the driver says it applied (NVAPI NGX override state).
    int forced = -1;     // Forced in the driver profile (NVIDIA app, DLSSX); 0 = not forced.
    int game = -1;       // The game's own hint, read in the game by the live limiter.
};
// The preset one part ends up with: applied, then forced, then the game's own.
int DlssEffectivePreset(const DlssPresetSource& source);
// The PRESET line: "K" when only Super Resolution is in use, else each part in
// use labeled, "SR K · RR E · FG B" ("—" for a part not known). Empty when
// no part is in use or none is known.
std::wstring DlssPresetSummary(const DlssPresetSource& sr, const DlssPresetSource& rr, const DlssPresetSource& fg);

// "Q · K · FG": the parts that are known, joined.
std::wstring UpscalerDetail(const std::wstring& quality, const std::wstring& preset, const std::wstring& extras);

} // namespace spikebuster::core
