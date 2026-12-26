#!/bin/sh
# Copies this folder into an app, or checks that an app's copy is unchanged.
#   sh kit.sh copy <app's rust folder>    replaces <folder>/appkit and writes <folder>/appkit.sum
#   sh kit.sh check                       run from the copy: fails when a file differs from appkit.sum
#   sh kit.sh build [cargo options]       run from the copy: the release build, without build paths and build time, then check-exe.py on
#                                         every exe and DLL: an exe then loads only Windows' own DLLs, and
#                                         nothing is wrong inside. Use it for all release builds, tested and published alike.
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
        [ "$(cd "$to" && pwd -P)" != "$(cd "$here" && pwd -P)" ] || { echo "$to is this folder itself"; exit 1; }
        rm -r "$to"
    fi
    cp -R "$here" "$to"
    sum "$to" > "$2/appkit.sum"
    # A line like "build/" in the app's .gitignore would leave files of the crate out of the app's repo.
    left=$(cd "$2" && find appkit -type f | git check-ignore --stdin 2>/dev/null || true)
    [ -z "$left" ] || printf 'NOT IN GIT, add !appkit/build/ or the like to .gitignore:\n%s\n' "$left"
    echo "appkit $(sed -n 's/^version = "\(.*\)"/\1/p' "$to/Cargo.toml" | head -1) copied to $to"
    ;;
check)
    sum "$here" | diff "$here/../appkit.sum" - && echo "appkit is unchanged"
    ;;
build)
    shift
    cd "$here/.."
    # 1.101.0 makes programs that crash on Windows, see check-exe.py.
    case "$(rustc --version)" in "rustc 1.100.1 "*) ;; *) echo "needs channel 1.100.1 in rust-toolchain.toml"; exit 1 ;; esac
    if grep -q '^trim-paths' Cargo.toml; then echo "take trim-paths out of Cargo.toml: 1.100.1 doesn't know it"; exit 1; fi
    home=${HOME:-/root}
    flags="['--remap-path-prefix=$home=home', '--remap-path-prefix=${RUSTUP_HOME:-$home/.rustup}=rust', '--remap-path-prefix=${CARGO_HOME:-$home/.cargo}=packages', '--remap-path-prefix=$PWD=.', '-Clink-arg=-Wl,--no-insert-timestamp']"
    cargo build --release --locked --config "target.x86_64-pc-windows-gnu.rustflags=$flags" \
        --config "target.i686-pc-windows-gnu.rustflags=$flags" "$@"
    set --
    out=${CARGO_TARGET_DIR:-target}
    for f in "$out"/x86_64-pc-windows-gnu/release/*.exe "$out"/x86_64-pc-windows-gnu/release/*.dll \
        "$out"/i686-pc-windows-gnu/release/*.exe "$out"/i686-pc-windows-gnu/release/*.dll; do
        [ ! -f "$f" ] || set -- "$@" "$f"
    done
    python3 -I "$here/check-exe.py" --protect "$@"
    python3 -I "$here/check-exe.py" "$@"
    ;;
*) sed -n '2,8p' "$0"; exit 2 ;;
esac
