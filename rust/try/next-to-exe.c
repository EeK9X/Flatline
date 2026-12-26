// A stand-in for one of Windows' DLLs, put next to the exe: writes a file when it is loaded.
// gcc -shared next-to-exe.c next-to-exe.def -o version.dll
#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID p) {
    if (why == DLL_PROCESS_ATTACH)
        CloseHandle(CreateFileA("loaded.txt", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0));
    return TRUE;
}
