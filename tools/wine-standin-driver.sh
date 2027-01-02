# Puts the Vulkan layer of tests/vulkan_pacing under the games this shell starts in Wine, until it ends. Sourced from the
# repository's folder: source tools/wine-standin-driver.sh <folder> [32]. Leaves the layer's log file in `log`.
g++ -std=c++20 -O1 -fPIC -shared -fvisibility=hidden ${2:+-m$2} -o "$1/libstandin_driver.so" tests/vulkan_pacing/standin_driver.cpp -pthread || return 100
# Wine runs without this shell's environment, so the layer goes where the Vulkan loader always looks.
layers=$HOME/.local/share/vulkan/implicit_layer.d
manifest=$layers/flatline_test_standin.json
log=/tmp/flatline-standin.log
mkdir -p "$layers"
trap 'rm -f "$manifest"' EXIT
sed "s|\./libstandin_driver.so|$1/libstandin_driver.so|" tests/vulkan_pacing/layer.json > "$manifest"
