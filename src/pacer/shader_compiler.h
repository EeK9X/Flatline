// FlatlinePacer.dll: compiles a shader (d3dcompiler_47.dll, part of Windows, loaded on first use).
#pragma once

#include <windows.h>
#include <d3dcompiler.h>

namespace flatline::motion {

inline HRESULT CompileShader(const char* source, size_t size, const char* entry, const char* target, ID3DBlob** blob, ID3DBlob** errors = nullptr) {
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    static const CompileFn compile = [] {
        HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
        return module ? reinterpret_cast<CompileFn>(reinterpret_cast<void*>(GetProcAddress(module, "D3DCompile"))) : nullptr;
    }();
    if (!compile) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    ID3DBlob* said = nullptr;
    const HRESULT hr = compile(source, size, "flatline-motion", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &said);
    if (errors) *errors = said;
    else if (said) said->Release();
    return hr;
}

} // namespace flatline::motion
