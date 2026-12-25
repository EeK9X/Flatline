#!/bin/sh
# The program as it is published: no paths of the PC that built it inside.
set -eu
cd "$(dirname "$0")"
cargo=${CARGO_HOME:-$HOME/.cargo}
rust=$(rustc --print sysroot)
# RUSTFLAGS takes the place of the flags in .cargo/config.toml, so they are here too.
export RUSTFLAGS="-Ctarget-feature=+crt-static --remap-path-prefix=$HOME=home --remap-path-prefix=$cargo=cargo \
--remap-path-prefix=$rust=rust --remap-path-prefix=$PWD=flatline"
cargo build --release --locked -p flatline "$@"
exe=${CARGO_TARGET_DIR:-target}/x86_64-pc-windows-gnu/release/Flatline-Rust.exe
if strings -a "$exe" | grep -F -e "$HOME" -e "$PWD"; then
  echo "A path of this PC is in the program." >&2
  exit 1
fi
if x86_64-w64-mingw32-objdump -p "$exe" | grep -iE 'DLL Name: (lib|.*stdc)'; then
  echo "It needs a DLL that Windows doesn't have." >&2
  exit 1
fi
