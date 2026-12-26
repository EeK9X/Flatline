// Made by build.sh from src/app/main.cpp.
#include "core/display_strobe.h"
#include "core/gsync.h"
#include "core/game_filter.h"
#include "core/latency.h"
#include "core/motion.h"
#include "core/moved_settings.h"
#include "core/osd.h"
#include "core/settings_file.h"
#include "core/shortcut_defaults.h"
#include "core/text.h"
#include "core/text_size.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <unistd.h>
namespace core = spikebuster::core;
namespace {
using core::Lower;
using core::Trim;
constexpr bool kExperimentalBuild = false;
constexpr const auto& kTextSizes = core::kTextSizeStops;
int TextSizeStop(int percent) { return core::TextSizeStopFor(percent); }
#define swscanf_s swscanf
std::filesystem::path SettingsPath() { return "/tmp/flatline-compare-" + std::to_string(getpid()) + ".ini"; }
std::filesystem::path OldSettingsPath() { return "/nowhere"; }
std::filesystem::path LegacyResIdSettingsPath() { return "/nowhere"; }
