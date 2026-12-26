#!/usr/bin/env python3
"""Checks a finished exe or DLL before it is published, without running it.

  python3 check-exe.py <file>...              thread-local offsets and build paths; exit code 1 when something is wrong
  python3 check-exe.py --move <file> <new>    writes the file as Windows loads it at another address, to test that one

Windows loads programs at an address of its choice and corrects the addresses inside them from a list in the file. Rust
1.101.0 with MinGW's linker puts thread-local offsets on that list, which are no addresses: the program then crashes at
its first thread-local. Wine loads an exe where it wants to be, so tests don't notice.
"""
import os, struct, sys

DIR64, HIGHLOW, ELSEWHERE = 10, 3, 0x7FF6A1230000


class Pe:
    def __init__(self, path):
        self.d = d = bytearray(open(path, "rb").read())
        at = struct.unpack_from("<I", d, 60)[0]
        if d[:2] != b"MZ" or d[at:at + 4] != b"PE\0\0":
            sys.exit(f"{path} is not a Windows program")
        count, size = struct.unpack_from("<H", d, at + 6)[0], struct.unpack_from("<H", d, at + 20)[0]
        self.opt = at + 24
        self.is64 = struct.unpack_from("<H", d, self.opt)[0] == 0x20B
        self.sections = [struct.unpack_from("<IIII", d, self.opt + size + 40 * i + 8) for i in range(count)]

    def offset(self, rva):
        for _, start, size, raw in self.sections:
            if start <= rva < start + size:
                return raw + rva - start
        sys.exit(f"address {rva:#x} is outside the file")

    def corrections(self):
        """Kind and place in the file of everything Windows changes when it moves the program."""
        rva, size = struct.unpack_from("<II", self.d, self.opt + (112 if self.is64 else 96) + 5 * 8)
        if not size:
            return
        at = self.offset(rva)
        end = at + size
        while at < end:
            page, length = struct.unpack_from("<II", self.d, at)
            if length < 8:
                break
            for k in range(at + 8, at + length, 2):
                v = struct.unpack_from("<H", self.d, k)[0]
                if v >> 12:
                    yield v >> 12, self.offset(page + (v & 0xFFF))
            at += length


def check(path):
    pe, wrong = Pe(path), []
    kinds = [kind for kind, _ in pe.corrections()]
    if not pe.is64:
        print(f"{path}: 32-bit, thread-local offsets can't be checked; build it with the same Rust version as the rest")
    elif not kinds:
        wrong.append("no list of addresses to correct")
    elif any(k != DIR64 for k in kinds):
        n = sum(k != DIR64 for k in kinds)
        wrong.append(f"{n} corrections that are no 64-bit addresses: crashes on Windows. Built with Rust 1.101.0?")
    home = os.path.expanduser("~")
    for word in {home, "/root/", "/home/", ".cargo", ".rustup", "C:\\Users\\"} - {"/", ""}:
        if any(word.encode(e) in pe.d for e in ("utf-8", "utf-16-le")):
            wrong.append(f'holds "{word}". Build it with: sh appkit/kit.sh build')
    for w in wrong:
        print(f"{path}: {w}")
    return not wrong


def move(path, new):
    pe = Pe(path)
    if not pe.is64:
        sys.exit("only for 64-bit files")
    delta = ELSEWHERE - struct.unpack_from("<Q", pe.d, pe.opt + 24)[0]
    for kind, at in pe.corrections():
        form, mask = ("<Q", 2**64 - 1) if kind == DIR64 else ("<I", 2**32 - 1)
        struct.pack_into(form, pe.d, at, struct.unpack_from(form, pe.d, at)[0] + delta & mask)
    struct.pack_into("<Q", pe.d, pe.opt + 24, ELSEWHERE)
    open(new, "wb").write(pe.d)


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 3 and a[0] == "--move":
        move(a[1], a[2])
    elif a and not a[0].startswith("-"):
        sys.exit(0 if all([check(p) for p in a]) else 1)
    else:
        sys.exit(__doc__)
