#include <windows.h>

// Transparent x86 version.dll proxy forwarding all 17 Windows Version API exports
// to the genuine system32/SysWOW64 version.dll without interfering with ReShade, DXVK, or Special K.

namespace
{
    HMODULE g_RealVersion = nullptr;
    FARPROC g_Procs[17]{};

    constexpr const char* kExportNames[17] = {
        "GetFileVersionInfoA",
        "GetFileVersionInfoByHandle",
        "GetFileVersionInfoExA",
        "GetFileVersionInfoExW",
        "GetFileVersionInfoSizeA",
        "GetFileVersionInfoSizeExA",
        "GetFileVersionInfoSizeExW",
        "GetFileVersionInfoSizeW",
        "GetFileVersionInfoW",
        "VerFindFileA",
        "VerFindFileW",
        "VerInstallFileA",
        "VerInstallFileW",
        "VerLanguageNameA",
        "VerLanguageNameW",
        "VerQueryValueA",
        "VerQueryValueW"
    };
}

void InitVersionProxy()
{
    if (g_RealVersion)
        return;

    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    wchar_t fullPath[MAX_PATH]{};
    lstrcpyW(fullPath, sysDir);
    lstrcatW(fullPath, L"\\version.dll");

    g_RealVersion = LoadLibraryW(fullPath);
    if (!g_RealVersion)
        return;

    for (int i = 0; i < 17; ++i)
        g_Procs[i] = GetProcAddress(g_RealVersion, kExportNames[i]);
}

extern "C" {
__declspec(naked) void Proxy_GetFileVersionInfoA()        { __asm { jmp dword ptr [g_Procs + 0 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoByHandle() { __asm { jmp dword ptr [g_Procs + 1 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoExA()      { __asm { jmp dword ptr [g_Procs + 2 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoExW()      { __asm { jmp dword ptr [g_Procs + 3 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoSizeA()    { __asm { jmp dword ptr [g_Procs + 4 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoSizeExA()  { __asm { jmp dword ptr [g_Procs + 5 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoSizeExW()  { __asm { jmp dword ptr [g_Procs + 6 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoSizeW()    { __asm { jmp dword ptr [g_Procs + 7 * 4] } }
__declspec(naked) void Proxy_GetFileVersionInfoW()        { __asm { jmp dword ptr [g_Procs + 8 * 4] } }
__declspec(naked) void Proxy_VerFindFileA()               { __asm { jmp dword ptr [g_Procs + 9 * 4] } }
__declspec(naked) void Proxy_VerFindFileW()               { __asm { jmp dword ptr [g_Procs + 10 * 4] } }
__declspec(naked) void Proxy_VerInstallFileA()            { __asm { jmp dword ptr [g_Procs + 11 * 4] } }
__declspec(naked) void Proxy_VerInstallFileW()            { __asm { jmp dword ptr [g_Procs + 12 * 4] } }
__declspec(naked) void Proxy_VerLanguageNameA()           { __asm { jmp dword ptr [g_Procs + 13 * 4] } }
__declspec(naked) void Proxy_VerLanguageNameW()           { __asm { jmp dword ptr [g_Procs + 14 * 4] } }
__declspec(naked) void Proxy_VerQueryValueA()             { __asm { jmp dword ptr [g_Procs + 15 * 4] } }
__declspec(naked) void Proxy_VerQueryValueW()             { __asm { jmp dword ptr [g_Procs + 16 * 4] } }
}

// Note: version.def maps the standard export names directly if named identically;
// Wait: let's match the exact C symbol names so version.def links cleanly without aliasing!
