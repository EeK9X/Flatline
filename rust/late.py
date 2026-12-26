#!/usr/bin/env python3
"""Makes Flatline-Rust.exe load Windows' DLLs only from the System folder, also those that DLLs load themselves.

  python3 late.py <exe>       changes the file; a second time changes nothing

Before a program starts, Windows loads every DLL in its import list, and a few of them could come from the program's own
folder: all but the ones Windows always has ready (its KnownDLLs). This moves those behind the end of the list, where
Windows doesn't look. app/src/late.rs loads them first thing in `main`, from the System folder.
"""
import struct
import sys

# Always Windows' own (KnownDLLs, and names that stand for a part of kernel32).
READY = {"kernel32.dll", "ntdll.dll", "kernelbase.dll", "msvcrt.dll", "user32.dll", "gdi32.dll", "advapi32.dll",
         "ole32.dll", "oleaut32.dll", "combase.dll", "shell32.dll"}
MARK = 0x4554414C
SIZE = 20


def main(path):
    with open(path, "rb") as f:
        d = bytearray(f.read())
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    count, opt_size = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    if d[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", d, opt)[0] != 0x20B:
        sys.exit(f"{path}: not a 64-bit program")
    sections = [struct.unpack_from("<IIII12xI", d, opt + opt_size + 40 * i + 8) for i in range(count)]

    def offset(rva):
        for size, start, raw_size, raw, flags in sections:
            if start <= rva < start + raw_size:
                return rva - start + raw, flags
        sys.exit(f"{path}: address {rva:#x} is in no section")

    table, flags = offset(struct.unpack_from("<I", d, opt + 112 + 8)[0])
    if not flags & 0x80000000:
        sys.exit(f"{path}: its import list is read-only")
    ready, late, at = [], [], table
    while any(d[at + 12:at + 16]):
        entry = bytes(d[at:at + SIZE])
        name = offset(struct.unpack_from("<I", entry, 12)[0])[0]
        name = d[name:d.index(0, name)].decode("ascii").lower()
        (ready if name in READY or name.startswith("api-ms-win-core-") else late).append((name, entry))
        at += SIZE
    if struct.unpack_from("<I", d, at + 4)[0] == MARK:
        return
    end = struct.pack("<IIIII", 0, MARK, len(late), 0, 0)
    d[table:at + SIZE] = b"".join([e for _, e in ready] + [end] + [e for _, e in late])
    struct.pack_into("<I", d, opt + 64, 0)  # No checksum; Windows checks it only for drivers.
    with open(path, "wb") as f:
        f.write(d)
    print("From the System folder, when the program starts:", ", ".join(sorted({n for n, _ in late})))


main(sys.argv[1])
