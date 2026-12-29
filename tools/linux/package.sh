#!/usr/bin/env bash
# Puts Flatline for Linux together in one folder, with the parts of Qt its window needs.
# Usage: tools/linux/package.sh <build folder> <Qt folder> <new folder, named Flatline>
set -euo pipefail
[ $# = 3 ] || { echo "Usage: $0 <build folder> <Qt folder> <new folder>" >&2; exit 2; }
root=$(cd "$(dirname "$0")/../.." && pwd)
build=$1 qt=$2 out=$3
[ ! -e "$out" ] || { echo "$out is already there." >&2; exit 1; }
mkdir -p "$out/window/lib" "$out/window/plugins" "$out/window/licenses"
cp "$build/linux/flatline" "$out/"
cp -r "$build/linux/share" "$out/"
cp "$build/linux/window/flatline-window" "$out/window/"
cp "$root/LICENSE.txt" "$root/THIRD-PARTY-NOTICES.txt" "$out/"
cp "$root/docs/LINUX.md" "$out/README.md"
printf '[Paths]\nPrefix = .\nPlugins = plugins\n' > "$out/window/qt.conf"

for plugin in platforms/libqxcb.so platforms/libqwayland.so platformthemes/libqxdgdesktopportal.so \
              wayland-shell-integration/libxdg-shell.so tls/libqopensslbackend.so; do
    mkdir -p "$out/window/plugins/$(dirname "$plugin")"
    cp "$qt/plugins/$plugin" "$out/window/plugins/$plugin"
done
# Their window frames on desktops that leave the frame to the program (GNOME).
cp -r "$qt/plugins/wayland-decoration-client" "$out/window/plugins/"

# The Qt libraries those need, and the small X11 helpers that not every system has.
needs() { LD_LIBRARY_PATH="$qt/lib" ldd "$@" 2>/dev/null | awk '$2 == "=>" { print $1, $3 }' | sort -u; }
mapfile -t programs < <(find "$out/window" -type f \( -name '*.so' -o -name flatline-window \))
while read -r name file; do
    case $name in
        libQt6*|libxcb-cursor.*|libxcb-icccm.*|libxcb-image.*|libxcb-keysyms.*|libxcb-render-util.*|libxcb-util.*|libxkbcommon-x11.*)
            cp -L "$file" "$out/window/lib/$name" ;;
    esac
done < <(needs "${programs[@]}")

find "$out" -type f \( -name '*.so*' -o -name flatline -o -name flatline-window \) -exec strip --strip-unneeded {} +
patchelf --set-rpath '$ORIGIN/lib' "$out/window/flatline-window"
for file in "$out"/window/lib/*; do patchelf --set-rpath '$ORIGIN' "$file"; done
for file in "$out"/window/plugins/*/*.so; do patchelf --set-rpath '$ORIGIN/../../lib' "$file"; done

cp "$qt/licenses/"* "$out/window/licenses/"
cp "$root/tools/linux/QT.txt" "$out/window/licenses/README.txt"
for package in libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-util1 libxkbcommon-x11-0; do
    cp "/usr/share/doc/$package/copyright" "$out/window/licenses/$package.txt"
done
files=$(find "$out" -type f -printf '%P\n' | sort)   # What Remove Flatline deletes.
echo "$files" > "$out/window/files.txt"
