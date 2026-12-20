// When ReShade or another tool wraps a game's swap chains (1.81): Flatline's
// limiter can't join that game while it runs (pacer/dxgi_join.h), so it joins
// it as it starts. Pure rules and text; no Windows headers.
#pragma once

#include "core/limiter_store.h"

#include <string>

namespace spikebuster::core {

// Flatline joins this game as Windows starts it, for its own limiter: the game
// was marked (GameRule::joinAtStart), uses Flatline's limiter and has a cap.
bool JoinsLiveAtStart(const GameRule& rule, LimiterEngine defaultEngine);

// Why the limiter isn't in the game yet (Overview tooltip and report).
// `wrapper`: "ReShade" or a file name; empty for "another tool".
std::wstring WrapperWaitText(const std::wstring& wrapper);

// The report's line for PacerBlock::dxgiJoin (DxgiJoin).
std::wstring DxgiJoinText(int join, const std::wstring& wrapper);

} // namespace spikebuster::core
