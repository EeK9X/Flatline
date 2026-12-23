#!/usr/bin/env bash
# Makes the Linux download in a clean Debian 12, whose older system libraries let it run on more systems than a build made
# here would. Needs Docker. Qt is built the first time (about 15 minutes) and kept in the output folder.
# Usage: tools/linux/release.sh <output folder>    makes Flatline-linux-preview.tar.gz, Flatline/ and qt/ there
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
if [ "${1:-}" != --inside ]; then
  mkdir -p "$1"
  exec docker run --rm --network host -v "$root:/src:ro" -v "$(cd "$1" && pwd):/out" -e SPIKEBUSTER_BUILD_NUMBER -e http_proxy -e https_proxy \
    debian:12 bash /src/tools/linux/release.sh --inside "$(id -u):$(id -g)"
fi
trap 'chown -R "$2" /out' EXIT
apt-get update -qq
apt-get install -y -qq --no-install-recommends ca-certificates $(cat "$root/tools/linux/packages.txt") >/dev/null
[ -d /out/qt ] || bash "$root/tools/linux/build-qt.sh" /out/qt 2>&1 | tail -3
cmake -G Ninja -S "$root" -B /tmp/build -DCMAKE_BUILD_TYPE=Release -DFLATLINE_LINUX_32=ON -DFLATLINE_QT=/out/qt >/dev/null
cmake --build /tmp/build --target flatline_command FlatlineLayer FlatlineLayer32 flatline_window_app | tail -1
rm -rf /out/Flatline
bash "$root/tools/linux/package.sh" /tmp/build /out/qt /out/Flatline
tar czf /out/Flatline-linux-preview.tar.gz --owner=0 --group=0 -C /out Flatline
