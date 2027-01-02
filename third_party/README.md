# Third-party code

All code here is vendored unmodified, except the PresentMon fixes listed below and two small Flatline patches to PresentMon marked `FLATLINE PATCH`. The first is an opt-in `mTrackImageLoads` flag that adds the Microsoft-Windows-Kernel-Process ImageLoad event, so Flatline sees DLLs (overlays, upscalers) load into the tracked game without polling. The second is an opt-in `mCountAppFrames` flag (2.02) that hands over the frame numbers of PC latency markers and the frame types of the Intel-PresentMon provider, without attaching them to presents as `mTrackFrameType` does, so every other number stays as it was. Both are off unless the consumer sets them. Re-apply them when upgrading PresentMon (search for `FLATLINE PATCH`). Each directory keeps its upstream license file, and `THIRD-PARTY-NOTICES.txt` at the top of the repository has them all for the download: update it with every change here.

| Directory | Upstream | Version | License | Used for |
| --- | --- | --- | --- | --- |
| `PresentMon/PresentData` | https://github.com/GameTechDev/PresentMon | v2.6.1 (95d0312) | MIT | ETW present tracking and analysis |
| `PresentMon/IntelPresentMon/CommonUtilities` (subset) | same | v2.6.1 | MIT | Logging, hashing and timing helpers that PresentData includes |
| `PresentMon/IntelPresentMon/CommonUtilities/mc`, `Math.h`, `cnr/FixedVector.h` | same | v2.6.1 | MIT | PresentMon's frame-metrics calculator, so SpikeBuster's frame times are computed exactly as PresentMon's console tool computes them |
| `PresentMon/IntelPresentMon/PresentMonAPI2/PresentMonAPI.h` | same | v2.6.1 | MIT | Enum definitions referenced by CommonUtilities |
| `cereal` | https://github.com/USCiLab/cereal | v1.3.2 | BSD-3-Clause | Required by PresentMon's logging headers |
| `nvapi` (headers, `amd64/nvapi64.lib`, `x86/nvapi.lib`) | https://github.com/NVIDIA/nvapi | main 70d337d (nvapi.h dated 2026-09-02) | MIT | Per-game NVIDIA driver frame-rate cap (driver settings API) and NVIDIA pacing (`NvAPI_D3D_SetSleepMode`) |
| `minhook` (include, src, LICENSE) | https://github.com/TsudaKageyu/minhook | master d1d72bc (2027-01-01) | BSD-2-Clause | Function hooks in FlatlinePacer.dll, the opt-in live frame limiter |
| `vulkan` (C headers only) | https://github.com/KhronosGroup/Vulkan-Headers | main 88487f6 (2026-11-06) | Apache-2.0 OR MIT | Vulkan types for the in-game limiter's vkQueuePresentKHR hook (vulkan-1.dll is loaded at run time) |
| `capframex` (license only) | https://github.com/CXWorld/CapFrameX | v1.9.2 (acd2613) | MIT | The OLED pixel orbit (`core::PixelOrbitOffset`) is ported from `OsdPixelOrbit.cs` |
| `crt-beam-simulator` (license only) | https://github.com/blurbusters/crt-beam-simulator | main (2024-2025) | MIT | The Motion tab's CRT beam mode: the beam and phosphor formula is rewritten in `src/pacer/motion_shader.h` for Flatline's subframe schedule (`core/motion.h`) |
| `lottes-rbf` (license only) | Timothy Lottes' rolling black frame shaders (RBF, BF2) on Shadertoy | 2024 | MIT | CRT beam's "Top to bottom, sharper" scan: the row timing is rewritten in `src/pacer/motion_shader.h` |
| `pumbo-autohdr` (license only) | https://github.com/Filoppi/PumboAutoHDR | main 915ae16 (2024-11) | MIT | "Make this game HDR": the highlight curve and the bright-color blend (by MaxG3D) are rewritten in `src/pacer/sdr_hdr.cpp` |
| `pawnio-modules` (`AMDFamily17.bin`, `IntelMSR.bin`, LICENSE) | https://github.com/namazso/PawnIO.Modules | release 0.2.12 (40a95f0) | LGPL-2.1-or-later | CPU temperature through the PawnIO driver (`src/core/pawnio.h`), Experimental build only. Signed by PawnIO's author, so they can't be changed; `SHA256SUMS` holds the release's checksums and `tools/lint.sh` checks them |
| (no folder) AMD Display Library | https://github.com/GPUOpen-LibrariesAndSDKs/display-library | 18.1 | MIT, Copyright (c) 2016 - 2022 Advanced Micro Devices, Inc. | `src/core/gpu_apis.h`: the layout of the few structures Flatline passes to the AMD driver |
| (no folder) Qt, base package only | https://download.qt.io/official_releases/qt/6.12/6.12.1/submodules/ | 6.12.1 with Qt's fix CVE-2026-124650 | LGPL-3.0 | The window of Flatline for Linux. `tools/linux/build-qt.sh` downloads, checks and builds it; the Windows app has none of it |
| `concurrentqueue` | https://github.com/cameron314/concurrentqueue | v1.0.4 | Simplified BSD / Boost | Required by PresentMon's logging channel |

Only the PresentMon files reachable from `PresentData` and `CommonUtilities/mc` are included. To upgrade, check out the new PresentMon tag, copy `PresentData/`, `CommonUtilities/mc/` and the same CommonUtilities files over these, and update the source list in the top-level `CMakeLists.txt` if PresentMon added or removed files.

## PresentMon fixes on top of v2.6.1 (1.15)

Three commits from CapFrameX's PresentMon build (https://github.com/DevTechProfile/CXPresentMon, MIT, the same fixes CapFrameX 1.9.2 ships as "CX-PresentMon 2.6.1"), applied to `PresentData` unchanged. Two of them are merged upstream into GameTechDev/PresentMon main; the third is CapFrameX's own.

| Commit | What it fixes |
| --- | --- |
| `a3a01e2f` | NVIDIA: a DWM flip's delay could land on the game's next flip and move its screen time (wrong display frame times on GeForce cards). |
| `11a32c78` (upstream #724) | Hardware flip queue with frame generation: flips still waiting for scan-out were marked discarded, so frames were reported as not displayed and the next frame got double the time. |
| `69dafa12` (upstream #703) | GPU queue cleanup, presents queued twice for DWM, swap chain pruning and process stop events behind a reused process id. |

When upgrading PresentMon, drop these if the new tag already contains them.
