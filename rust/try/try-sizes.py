#!/usr/bin/env python3
"""Finds out when Windows takes its DLLs only from the System folder. Run on Windows with gcc on the PATH:

  python try-sizes.py <work folder> [an exe that imports version.dll]...

The work folder must not exist yet. If cl.exe is on the PATH too (a developer command prompt), Microsoft's own linker
makes the exes to compare with. Every line of the result: what was tried, whether the program ran, and whether the
stand-in version.dll next to it was loaded ("System" is what we want).
"""
import importlib.util, os, shutil, struct, subprocess, sys, time

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("check_exe", os.path.join(here, "appkit", "check-exe.py"))
ce = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ce)
gcc, runner = os.environ.get("GCC", "gcc"), os.environ.get("RUNNER", "").split()
work, more = os.path.abspath(sys.argv[1]), [os.path.abspath(p) for p in sys.argv[2:]]
os.makedirs(work)
os.chdir(work)

open("small.c", "w").write(r"""
#include <windows.h>
#include <stdio.h>
#ifdef MANY
#include <dwmapi.h>
#include <winhttp.h>
#include <commdlg.h>
#include <shellapi.h>
#include <ole2.h>
#endif
int main(void) {
    DWORD n; char p[MAX_PATH] = "?";
    GetFileVersionInfoSizeW(L"none", &n);
#ifdef MANY
    if (GetTickCount() == 1) { DwmFlush(); WinHttpCheckPlatform(); GetOpenFileNameW(0); DragFinish(0); OleInitialize(0); }
#endif
    GetModuleFileNameA(GetModuleHandleA("version.dll"), p, MAX_PATH);
    puts(p);
    return 0;
}
""")
LIBS = ["version", "dwmapi", "winhttp", "comdlg32", "shell32", "ole32", "user32"]


def build(*cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.exit(f"{' '.join(cmd)}\n{r.stdout}")


build(gcc, "-shared", os.path.join(here, "next-to-exe.c"), os.path.join(here, "next-to-exe.def"), "-o", "version.dll")
build(gcc, "small.c", "-o", "small.exe", "-lversion")
build(gcc, "-DMANY", "small.c", "-o", "many.exe", *["-l" + n for n in LIBS])


def protect(size, subsystem=None):
    def change(path):
        ce.LOAD_CONFIG = {True: (size, 0x4E), False: (0x40, 0x36)}
        ce.protect(path)
        if subsystem:
            d = bytearray(open(path, "rb").read())
            opt = struct.unpack_from("<I", d, 60)[0] + 24
            struct.pack_into("<HH", d, opt + 40, subsystem, 0)  # operating system
            struct.pack_into("<HH", d, opt + 48, subsystem, 0)  # subsystem
            open(path, "wb").write(d)
    return change


def attempt(name, exe, change=None):
    d = os.path.join(work, "".join(c if c.isalnum() else "-" for c in name))
    os.makedirs(d)
    to = os.path.join(d, os.path.basename(exe))
    shutil.copy(exe, to)
    shutil.copy("version.dll", d)
    if change:
        change(to)
    out = open(os.path.join(d, "out.txt"), "w+")
    p = subprocess.Popen(runner + [to], cwd=d, stdout=out, stderr=subprocess.DEVNULL)
    try:
        p.wait(6)
        ran = f"exit code {p.returncode & 0xFFFFFFFF:#x}"
    except subprocess.TimeoutExpired:
        ran = "running after 6 s"
        p.kill()
        p.wait()
    time.sleep(0.5)
    out.seek(0)
    where = "NEXT TO THE EXE" if os.path.exists(os.path.join(d, "loaded.txt")) else "System"
    print(f"{name:44} {ran:20} {where:16} {out.read().strip()}", flush=True)


for exe in ["small.exe", "many.exe"] + more:
    n = os.path.basename(exe)
    attempt(f"{n} unchanged", exe)
    for size in (0x70, 0x94, 0xA0, 0x100, 0x118, 0x140):
        attempt(f"{n} size {size:#x}", exe, protect(size))
    attempt(f"{n} size 0x140 for Windows 10", exe, protect(0x140, 10))
if shutil.which("cl"):
    for name, extra in (("ms", []), ("ms-flag", ["/DEPENDENTLOADFLAG:0x800"])):
        build("cl", "/nologo", "small.c", f"/Fe:{name}.exe", "/link", "version.lib", *extra)
        attempt(f"{name}.exe, Microsoft's linker", f"{name}.exe")
        pe = ce.Pe(f"{name}.exe")
        rva, size = struct.unpack_from("<II", pe.d, pe.opt + 112 + 80)
        at = pe.offset(rva)
        print(f"  its load configuration: {size:#x} in the header, {pe.d[at:at + 0x140].hex()}")
        head = pe.d[pe.opt:pe.opt + 112].hex()
        print(f"  its header: {head}")
else:
    print("no cl.exe here: nothing to compare with")
