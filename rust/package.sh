#!/bin/sh
# Makes the zip and latest.json of the preview in rust/out.
#   sh package.sh <folder with the workflow's three DLLs> <PresentMon.exe>
# The DLLs are the "native" files of a passed run of .github/workflows/rust.yml.
set -eu
native=$(cd "$1" && pwd)
presentmon=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
cd "$(dirname "$0")"
version=$(sed -n 's/^version = "\(.*\)"/\1/p' Cargo.toml | head -1)
name=Flatline-Rust-$version-portable.zip

# PresentMon 2.6.1, the same file as in the normal version.
echo "809c339627136cb618b1c702a330045614d90bed42a9a4c74f0d817d8142845a  $presentmon" | sha256sum -c - >/dev/null
sh appkit/kit.sh check
sh build.sh

rm -rf out
to=out/Flatline-Rust
mkdir -p "$to"
cp target/x86_64-pc-windows-gnu/release/Flatline-Rust.exe "$presentmon" "$to"
cp "$native/FlatlineTrace.dll" "$native/FlatlineRustPacer.dll" "$native/FlatlineRustPacer32.dll" "$to"
cp ../LICENSE.txt "$to"
sed 's/$/\r/' package/README.txt > "$to/README.txt"

part() {
    printf '\n\n==== %s ====\n\n' "$1"
    shift
    for file; do tr -d '\r' < "../third_party/$file" | sed '1s/^\xEF\xBB\xBF//'; done
}
{
    tr -d '\r' < appkit/THIRD-PARTY.txt
    part "PresentMon.exe and FlatlineTrace.dll: PresentMon" PresentMon/LICENSE.txt PresentMon/THIRD_PARTY.txt
    part "FlatlineTrace.dll: cereal" cereal/LICENSE
    part "FlatlineTrace.dll: concurrentqueue" concurrentqueue/LICENSE.md
    part "FlatlineRustPacer.dll and FlatlineRustPacer32.dll: MinHook" minhook/LICENSE.txt
    part "FlatlineRustPacer.dll and FlatlineRustPacer32.dll: Vulkan-Headers" vulkan/LICENSE.md
    part "FlatlineRustPacer.dll and Flatline-Rust.exe: NVAPI" nvapi/License.txt
    part "FlatlineRustPacer.dll and FlatlineRustPacer32.dll: CRT Beam Simulator" crt-beam-simulator/LICENSE.txt
    part "FlatlineRustPacer.dll and FlatlineRustPacer32.dll: Timothy Lottes' filter" lottes-rbf/LICENSE.txt
    part "Make this game HDR: PumboAutoHDR" pumbo-autohdr/LICENSE.md
    part "Overlay (OLED pixel shift, Tiles): CapFrameX" capframex/LICENSE.txt
} | sed 's/$/\r/' > "$to/THIRD-PARTY.txt"

python3 -I appkit/check-exe.py "$to"/Flatline*.exe "$to"/Flatline*.dll
for file in "$to"/*.dll "$to"/*.exe; do
    x86_64-w64-mingw32-objdump -p "$file" | sed -n 's/.*DLL Name: //p' | grep -iE 'winpthread|libgcc|stdc\+\+|vcruntime|msvcp|ucrtbased' && { echo "$file needs a DLL Windows doesn't have" >&2; exit 1; }
done
(cd out && find Flatline-Rust -type f | LC_ALL=C sort | zip -qX9 "$name" -@)
python3 -I - "$version" "out/$name" package/notes.txt > out/latest.json <<'P'
import hashlib, json, os, sys
version, zip, notes = sys.argv[1:]
print(json.dumps({"version": version, "zip": os.path.basename(zip), "sha256": hashlib.sha256(open(zip, "rb").read()).hexdigest(),
                  "notes": open(notes, encoding="utf-8").read().strip()}, indent=2))
P
ls -l out "$to"
