// FlatlinePacer.dll (2.25): where the display is in its refresh, for Hide tearing (core/tear_hide.h).
//
// A thread of its own asks Windows for the line the display draws, about 30 times a second while it looks
// and 10 times after that (D3DKMTGetScanLine), so the game's threads never wait for it. It sleeps while nobody asks.
#pragma once

#include <windows.h>

#include <cstdint>

#include "core/tear_hide.h"

namespace flatline::display {

struct Reading {
    bool known = false;      // Windows says where the display is.
    spikebuster::core::RefreshPhase::Verdict verdict = spikebuster::core::RefreshPhase::Verdict::Looking;
    spikebuster::core::RefreshGrid grid;
    double hz = 0;           // The display mode's.
    double blank = 0;        // The blank's share of a refresh.
};

// Each frame, from the thread that presents. `settled`: the game runs at the rate the look needs; readings before
// that don't count. `testMilliHz`: PacerBlock::testScreenMilliHz.
Reading Ask(bool settled, int32_t testMilliHz);
// Nobody needs it any more.
void Stop();
// Tests only, for the made-up display that follows the game: a frame was let go.
void NoteFrame(int64_t qpc);

} // namespace flatline::display
