// Lets the DLL stand in for the Windows system file version.dll: every function is passed on to
// the real one in System32. Not needed if you load the fix yourself with LoadLibrary.
#include <windows.h>
#include <cstring>

typedef UINT64 (*AnyFn)(UINT64, UINT64, UINT64, UINT64, UINT64, UINT64, UINT64, UINT64);

static AnyFn realFunction(const char* name) {
    char path[MAX_PATH + 16];
    UINT n = GetSystemDirectoryA(path, MAX_PATH);
    strcpy_s(path + n, 16, "\\version.dll");
    HMODULE real = LoadLibraryA(path);
    AnyFn function = real ? (AnyFn)GetProcAddress(real, name) : nullptr;
    if (!function) RaiseFailFastException(nullptr, nullptr, 0);
    return function;
}

// None of these functions takes more than 8 arguments, all of them integers or pointers, so one
// signature fits all. version.def gives them their public names.
#define FORWARD(name)                                                                                     \
    extern "C" UINT64 fwd_##name(UINT64 a, UINT64 b, UINT64 c, UINT64 d, UINT64 e, UINT64 f, UINT64 g, UINT64 h) { \
        static AnyFn real = realFunction(#name);                                                          \
        return real(a, b, c, d, e, f, g, h);                                                              \
    }

FORWARD(GetFileVersionInfoA)
FORWARD(GetFileVersionInfoByHandle)
FORWARD(GetFileVersionInfoExA)
FORWARD(GetFileVersionInfoExW)
FORWARD(GetFileVersionInfoSizeA)
FORWARD(GetFileVersionInfoSizeExA)
FORWARD(GetFileVersionInfoSizeExW)
FORWARD(GetFileVersionInfoSizeW)
FORWARD(GetFileVersionInfoW)
FORWARD(VerFindFileA)
FORWARD(VerFindFileW)
FORWARD(VerInstallFileA)
FORWARD(VerInstallFileW)
FORWARD(VerLanguageNameA)
FORWARD(VerLanguageNameW)
FORWARD(VerQueryValueA)
FORWARD(VerQueryValueW)
