#!/bin/sh
# Builds the program that gives the C++ version's answers. Usage: build.sh <output folder>; needs g++ with C++20.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$here/../..
out=$1
mkdir -p "$out"
# LoadSettings lives in main.cpp, among the window code: take the settings and the function out as they are.
{
    cat "$here/settings_head.cpp"
    sed -n '/^constexpr std::array<int, 7> kRenderScaleValues/,/^struct Snapshot {/p' "$root/src/app/main.cpp" | sed '$d'
    echo 'Settings g_settings;'
    sed -n '/^std::string ReadBytes(/,/^}/p; /^void LoadSettings() {/,/^}/p' "$root/src/app/main.cpp"
    cat "$here/settings_tail.cpp"
} > "$out/settings.cpp"
cmake -S "$root" -B "$out/core" -DCMAKE_BUILD_TYPE=Release -DSPIKEBUSTER_BUILD_TESTS=OFF > /dev/null
cmake --build "$out/core" --parallel --target spikebuster_core > /dev/null
g++ -std=c++20 -O1 -I"$root/src" -I"$here" -o "$out/old" "$here/old.cpp" "$out/settings.cpp" "$out/core/libspikebuster_core.a"
g++ -std=c++20 -O1 -I"$root/src" -I"$here" -o "$out/old_measure" "$here/old_measure.cpp" "$out/core/libspikebuster_core.a"
