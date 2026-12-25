#pragma once
#include "core/pacer_protocol.h"

// Gives the game back its own frame rate and picture when Flatline is gone, however it ended.
void StartGuard(spikebuster::core::PacerBlock* block);
