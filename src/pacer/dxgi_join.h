// How FlatlinePacer.dll finds a DXGI game's Present without upsetting other tools (1.81).
//
// Before 1.81 the DLL always made a throwaway Direct3D device and swap chain in
// the game to read where Present is. ReShade (and so its add-ons, such as Luma
// and RenoDX) makes every new swap chain in the game its own, the throwaway
// one included, and an add-on that didn't expect it could crash the game
// (Luma 3.1). When such a tool is there, the DLL now makes no device or swap
// chain: it hooks the DXGI factory's swap chain functions instead, so the next
// swap chain the game makes brings its Present (the way Materia's menu does it).
#pragma once

#include <cstddef>

struct IDXGIFactory1;

namespace flatline::dxgijoin {

// True when another tool in the game wraps every new DXGI swap chain: a module
// exports ReShade's add-on entry point, or the DXGI factory's swap chain
// functions point into a module outside Windows' system folder and outside the
// DXGI module itself (a replaced function table entry). `name` (optional, `size`
// characters) gets the tool's name for the report: "ReShade" or the module's file name.
// Makes a DXGI factory (no device, no swap chain) for the second check.
bool CreationWrapped(wchar_t* name, size_t size);

// A factory from the game's own dxgi.dll (no device, no swap chain); nullptr if
// it can't be made. The caller releases it.
IDXGIFactory1* NewFactory();

} // namespace flatline::dxgijoin
