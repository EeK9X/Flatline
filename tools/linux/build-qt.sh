#!/usr/bin/env bash
# Builds the Qt that draws Flatline's window on Linux: only the base package, from qt.io's own source, with the one
# security fix Qt published for it after 6.12.1. Usage: tools/linux/build-qt.sh <folder to install it in>
# Needs the packages in tools/linux/packages.txt. Takes about 10 minutes on 4 cores.
set -euo pipefail
[ $# = 1 ] || { echo "Usage: $0 <folder to install Qt in>" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"; prefix=$(cd "$1" && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
site=https://download.qt.io/official_releases/qt/6.12

get() {   # name, address, SHA-256
    curl -fsSL --retry 3 -o "$work/$1" "$2"
    echo "$3  $work/$1" | sha256sum -c --quiet
}
get qtbase.tar.xz $site/6.12.1/submodules/qtbase-everywhere-src-6.12.1.tar.xz cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53
get fonts.diff $site/CVE-2026-124650-qtbase-6.12.diff 812f1e21def071abf5289fb6a117c055bafcbece00c1b7a16426d5a32cae1e40

mkdir "$work/src" "$work/build"
tar -C "$work/src" --strip-components=1 -xf "$work/qtbase.tar.xz"
(cd "$work/src" && GIT_CEILING_DIRECTORIES="$work" git apply --include='src/*' "$work/fonts.diff")

# Left out: everything the window doesn't use. ICU alone would add 36 MB.
cd "$work/build"
"$work/src/configure" -prefix "$prefix" -release -shared -optimize-size -nomake examples -nomake tests -no-pch \
    -no-opengl -no-icu -no-glib -no-gif -no-libjpeg -no-gtk -openssl-runtime -no-feature-sql -no-feature-testlib \
    -no-feature-printsupport -no-feature-concurrent -no-feature-dtls -no-feature-ocsp -no-feature-gssapi -no-feature-brotli -no-feature-vulkan -no-feature-linuxfb \
    -no-feature-vnc -no-feature-libinput -no-feature-evdev -no-feature-tslib -no-feature-libudev -no-feature-zstd \
    -no-feature-pdf -qt-zlib -qt-libpng -qt-freetype -qt-harfbuzz -qt-pcre -qt-doubleconversion \
    -bundled-xcb-xinput -xcb -feature-wayland-client -no-feature-wayland-server -fontconfig -dbus-runtime
cmake --build . --parallel
cmake --install . >/dev/null
mkdir -p "$prefix/licenses"
cp "$work/src/LICENSES/LGPL-3.0-only.txt" "$work/src/LICENSES/GPL-3.0-only.txt" "$prefix/licenses/"
python3 "$here/qt-notices.py" "$work/src" "$prefix/licenses/Qt-third-party.txt"
echo "Qt $("$prefix/bin/qmake" -query QT_VERSION) is in $prefix"
