// Flatline.exe --motion-test and --motion-selftest (1.24): a test pattern that
// runs Flatline's motion clarity engine (FlatlinePacer.dll) in a window of its
// own, without a game, and an automatic check of the engine for the build.
#pragma once

#include <windows.h>

#include <string>

namespace flatline::motiontest {

// --motion-test <mode> <gainMilli> <gammaMilli> <x> <y>: full screen on the
// monitor holding (x, y). Keys: 1 to 4 mode, C split screen, F frame rate,
// A graphics API (Direct3D 11, 12, Vulkan, Direct3D 9, OpenGL), Up and Down
// speed, Esc closes.
int RunTest(HINSTANCE instance, const std::wstring& commandLine, bool experimentalBuild);

// --strobe-test <x> <y> (1.99): the test picture for a display's own strobing (core::StrobeTestFor),
// full screen on the display at that point, until a key or a click.
int RunStrobeTest(HINSTANCE instance, const std::wstring& commandLine);

// --motion-selftest <folder> [api,api]: runs every API (or only those named) (software rendering where there
// is one: WARP, Mesa) in every mode in child processes, captures refreshes as
// BMP files and writes results.txt. Returns 0 when every run presented its
// refreshes; an API the computer doesn't have is skipped (results.txt says so).
int RunSelfTest(const std::wstring& commandLine);

// --motion-selftest-run <folder> <d3d11|d3d12|vulkan|d3d9|d3d9ex|opengl> <mode> <compare>: one run.
int RunSelfTestChild(HINSTANCE instance, const std::wstring& commandLine);

// --latency-selftest <folder> [apis] (1.39): Low latency pacing's GPU lag cut in a
// GPU-bound WARP window, Direct3D 11 and 12, cut off and on, and the load-based cap;
// with a list of APIs only the load-based cap in those. Writes results.txt.
int RunLatencySelfTest(const std::wstring& commandLine);
// --latency-selftest-run <folder> <d3d11|d3d12> <cut 0|1>: one run.
int RunLatencySelfTestChild(HINSTANCE instance, const std::wstring& commandLine);
// --loadcap-selftest-run <folder> <api> <low latency 0|1> (1.90): the load-based cap; run by --latency-selftest too.
int RunLoadCapSelfTestChild(HINSTANCE instance, const std::wstring& commandLine);
// --tearhide-selftest-run <folder> <api> <variant> (2.25): Hide tearing; the same.
int RunTearHideSelfTestChild(HINSTANCE instance, const std::wstring& commandLine);

// --probe-selftest <folder> (1.81): a running game whose swap chains another tool
// wraps the way ReShade does (the DXGI factory's function table entries replaced).
// FlatlinePacer.dll must make no device or swap chain of its own there (Luma 3.1
// crashed on Flatline's), say it waits, and pace the next swap chain the game makes.
// Writes results.txt in <folder>; exit code 0 when it passes.
int RunProbeSelfTest(const std::wstring& commandLine);
// --probe-selftest-run <folder>: one run of it, in its own process.
int RunProbeSelfTestChild(HINSTANCE instance, const std::wstring& commandLine);

} // namespace flatline::motiontest
