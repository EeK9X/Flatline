#!/bin/sh
# Copies this folder into an app, or checks that an app's copy is unchanged.
#   sh kit.sh copy <app's rust folder>    replaces <folder>/appkit and writes <folder>/appkit.sum
#   sh kit.sh check                       run from the copy: fails when a file differs from appkit.sum
# The master is EeK9X/dev-rules rust/appkit. Change it there, never in a copy.
set -eu
here=$(cd "$(dirname "$0")" && pwd)

sum() { (cd "$1" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(tr -d '\r' < "$f" | sha256sum | cut -d' ' -f1)" "$f"; done); }

case "${1:-}" in
copy)
    to=$2/appkit
    [ -d "$2" ] || { echo "no folder $2"; exit 1; }
    if [ -e "$to" ]; then
        grep -q '^name = "appkit"' "$to/Cargo.toml" || { echo "$to is not appkit"; exit 1; }
        rm -r "$to"
    fi
    cp -R "$here" "$to"
    sum "$to" > "$2/appkit.sum"
    echo "appkit $(sed -n 's/^version = "\(.*\)"/\1/p' "$to/Cargo.toml" | head -1) copied to $to"
    ;;
check)
    sum "$here" | diff "$here/../appkit.sum" - && echo "appkit is unchanged"
    ;;
*) sed -n '2,5p' "$0"; exit 2 ;;
esac
