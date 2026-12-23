// Flatline for Linux: a game's saved cap, read by the layer inside the game and written by the `flatline` command.
#pragma once

#include "core/limiter_store.h"

#include <string>

namespace flatline::linux_app {

std::wstring Widen(const std::string& utf8);
std::string Narrow(const std::wstring& text);

// Profiles have the same format as on Windows (core/limiter_store.h).
std::string ProfilePath(const std::string& dataFolder, const std::string& gameName);
bool LoadProfile(const std::string& path, spikebuster::core::GameRule& rule);
bool SaveProfile(const std::string& path, const std::string& gameName, const spikebuster::core::GameRule& rule);

} // namespace flatline::linux_app
