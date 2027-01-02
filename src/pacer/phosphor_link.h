// Flatline's motion clarity together with Phosphor, EeK's CRT filter app, in the same game (2.26). Steady motion has to move
// the game's own picture: scanlines already in it stand still while the picture under them moves, and hide any movement up
// or down. So Flatline copies the picture without the filter, and Phosphor filters Flatline's window instead.
#pragma once

#include <windows.h>

namespace flatline::phosphor {

// Phosphor's, on the game's swap chain during its present only: the finished frame without the filter, as an interface
// (ID3D11Texture2D or ID3D12Resource on the game's device, like the back buffer; Direct3D 12: in the common state, with its
// copy already submitted).
inline constexpr GUID kUnfilteredPicture{0x390432fa, 0x2e0a, 0x44b6, {0x98, 0x08, 0x76, 0x7f, 0xf3, 0x04, 0x62, 0xdc}};
// Flatline's, on its own swap chain: a DWORD, 1 while the pictures it presents have no filter. Not there: Flatline can't tell.
inline constexpr GUID kPictureHasNoFilter{0x5cd8e02f, 0x2ec0, 0x48b5, {0x87, 0x75, 0xd2, 0xee, 0x26, 0xb2, 0x68, 0xbe}};

} // namespace flatline::phosphor
