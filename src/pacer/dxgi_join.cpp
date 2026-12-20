#include "pacer/dxgi_join.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cwchar>
#include <iterator>

namespace flatline::dxgijoin {

namespace {

HMODULE ModuleOf(const void* address) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(address), &module);
    return module;
}

// Windows' own DLLs can be spread over several modules; none of them is another
// tool. The Windows folder, not System32: 32-bit games load them from SysWOW64.
bool InWindowsFolder(HMODULE module) {
    wchar_t path[MAX_PATH]{}, windows[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    const UINT windowsLength = GetSystemWindowsDirectoryW(windows, MAX_PATH);
    if (!length || length >= MAX_PATH || !windowsLength || windowsLength >= MAX_PATH || length <= windowsLength) return false;
    return CompareStringOrdinal(path, static_cast<int>(windowsLength), windows, static_cast<int>(windowsLength), TRUE) == CSTR_EQUAL && path[windowsLength] == L'\\';
}

void Copy(wchar_t* name, size_t size, const wchar_t* text) {
    if (name && size) wcsncpy_s(name, size, text, _TRUNCATE);
}

void CopyModuleName(wchar_t* name, size_t size, HMODULE module) {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(module, path, MAX_PATH)) return Copy(name, size, L"another tool");
    const wchar_t* slash = wcsrchr(path, L'\\');
    Copy(name, size, slash ? slash + 1 : path);
}

bool ExportsReShade() {
    HMODULE modules[1024]{};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return false;
    const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), static_cast<DWORD>(std::size(modules)));
    for (DWORD i = 0; i < count; ++i)
        if (GetProcAddress(modules[i], "ReShadeRegisterAddon")) return true;
    return false;
}

} // namespace

IDXGIFactory1* NewFactory() {
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    auto create = dxgi ? reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    IDXGIFactory1* factory = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return nullptr;
    return factory;
}

bool CreationWrapped(wchar_t* name, size_t size) {
    Copy(name, size, L"");
    if (ExportsReShade()) { Copy(name, size, L"ReShade"); return true; }
    IDXGIFactory1* factory = NewFactory();
    if (!factory) return false;
    bool wrapped = false;
    // A table entry pointing outside the module that holds the table, and outside Windows: a replaced entry.
    auto check = [&](IUnknown* object, std::initializer_list<int> slots) {
        void** table = *reinterpret_cast<void***>(object);
        const HMODULE home = ModuleOf(table);
        if (!home) return;
        for (int slot : slots) {
            const HMODULE owner = ModuleOf(table[slot]);
            if (wrapped || !owner || owner == home || InWindowsFolder(owner)) continue;
            wrapped = true;
            CopyModuleName(name, size, owner);
        }
    };
    check(factory, {10});   // CreateSwapChain
    IDXGIFactory2* factory2 = nullptr;
    if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2))) && factory2) {
        check(factory2, {15, 16});   // CreateSwapChainForHwnd, CreateSwapChainForCoreWindow
        factory2->Release();
    }
    factory->Release();
    return wrapped;
}

} // namespace flatline::dxgijoin
