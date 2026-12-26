#!/bin/sh
# The program as it is published: no paths of the PC that built it inside, and only DLLs that Windows has.
set -eu
cd "$(dirname "$0")"
exe=target/x86_64-pc-windows-gnu/release/Flatline-Rust.exe
sh appkit/kit.sh build -p flatline
if x86_64-w64-mingw32-objdump -p $exe | grep -iE 'DLL Name: (lib|.*stdc)'; then
  echo "It needs a DLL that Windows doesn't have." >&2
  exit 1
fi
python3 -I late.py $exe
python3 -I appkit/check-exe.py $exe
