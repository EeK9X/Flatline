#include "core/game_join.h"

#include "core/pacer_protocol.h"

namespace spikebuster::core {

bool JoinsLiveAtStart(const GameRule& rule, LimiterEngine defaultEngine) {
    const LimiterEngine engine = rule.engine == LimiterEngine::Default ? defaultEngine : rule.engine;
    return rule.joinAtStart && engine == LimiterEngine::Live && rule.mode != LimiterMode::Off;
}

std::wstring WrapperWaitText(const std::wstring& wrapper) {
    const std::wstring tool = wrapper.empty() ? L"Another tool" : wrapper;
    return tool + L" is in this game, so Flatline's limiter can only join the game as it starts. "
                  L"Restart the game with Flatline running; from then on Flatline joins it at the start.";
}

std::wstring DxgiJoinText(int join, const std::wstring& wrapper) {
    const std::wstring tool = wrapper.empty() ? L"another tool" : wrapper;
    switch (join) {
    case kDxgiJoinWaiting: return L"waiting for the game to make a swap chain (" + tool + L" wraps them; restart the game)";
    case kDxgiJoinFound: return L"found when the game made its swap chain (" + tool + L" wraps them)";
    default: return L"probe";
    }
}

} // namespace spikebuster::core
