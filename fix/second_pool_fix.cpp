// Second Pool: in-memory fix for affected NVIDIA OpenGL drivers (nvoglv64.dll, x64).
//
// Problem   At thread exit the driver frees the thread's memory pool in its TLS callback.
//           Its DllMain runs after that and allocates again, which creates a second pool.
//           The cleanup has already happened, so nothing ever frees that one.
// Fix       Call the driver's own pool cleanup once more, right after its DllMain.
// How       Redirect one CALL instruction inside the driver's C runtime start-up code.
//
// Only the memory of the current process changes, never a file. Both addresses are found
// by structure and code pattern. If anything looks different, the driver is left untouched.
//
// Build as version.dll and place it next to a program that imports VERSION.dll, or load it
// under any name with LoadLibrary. See README.md.
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <cwchar>

typedef unsigned char u8;
typedef BOOL(WINAPI* DllMainFn)(HMODULE, DWORD, void*);
typedef void (*PoolCleanupFn)(void* pool);   // nullptr = the pool of the calling thread

static HMODULE       thisDll;
static DllMainFn     driverDllMain;
static PoolCleanupFn driverPoolCleanup;

// ---------------------------------------------------------------------------------------
// Messages: console (if there is one) and <dll name>.log next to the DLL
// ---------------------------------------------------------------------------------------
static void say(const char* text) {
    char line[500], path[MAX_PATH];
    DWORD written;
    int length = sprintf_s(line, "[second-pool-fix] %s\r\n", text);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, line, length, &written, nullptr);

    DWORD n = GetModuleFileNameA(thisDll, path, MAX_PATH);
    if (n < 5 || n >= MAX_PATH) return;
    strcpy_s(path + n - 4, 5, ".log");
    HANDLE log = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (log == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    length = sprintf_s(line, "%04d-%02d-%02d %02d:%02d:%02d  process %lu  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId(), text);
    WriteFile(log, line, length, &written, nullptr);
    CloseHandle(log);
}

// Driver version from the version resource: file version 32.0.16.2147 -> 621.47
static void driverVersion(HMODULE driver, char* out, int size) {
    strcpy_s(out, size, "unknown");
    HRSRC resource = FindResourceA(driver, MAKEINTRESOURCEA(1), (char*)RT_VERSION);
    HGLOBAL loaded = resource ? LoadResource(driver, resource) : nullptr;
    const u8* data = loaded ? (const u8*)LockResource(loaded) : nullptr;
    DWORD bytes = resource ? SizeofResource(driver, resource) : 0;
    for (DWORD i = 0; data && i + sizeof(VS_FIXEDFILEINFO) <= bytes; i += 4) {
        const VS_FIXEDFILEINFO* info = (const VS_FIXEDFILEINFO*)(data + i);
        if (info->dwSignature != 0xFEEF04BD) continue;
        DWORD v = HIWORD(info->dwFileVersionLS) % 10 * 10000 + LOWORD(info->dwFileVersionLS);
        sprintf_s(out, size, "%lu.%02lu", v / 100, v % 100);
        return;
    }
}

// ---------------------------------------------------------------------------------------
// Finding the two places in the driver
// ---------------------------------------------------------------------------------------

// Compares code with a pattern such as "e8 ? ? ? ?" (? = any byte).
static bool matches(const u8* code, const char* pattern) {
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (; *pattern; code++) {
        if (*pattern == ' ') pattern++;
        if (*pattern == '?') { pattern++; continue; }
        if (*code != digit(pattern[0]) * 16 + digit(pattern[1])) return false;
        pattern += 2;
    }
    return true;
}

struct Places {
    u8* callSite;      // the CALL to DllMain inside the C runtime's dispatcher
    u8* dllMain;       // where that CALL goes
    u8* poolCleanup;   // mimalloc's "this thread is done" function
};

// Returns nullptr if both places were found, otherwise the reason.
static const char* findPlaces(u8* base, Places* found) {
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    u8* end = base + nt->OptionalHeader.SizeOfImage - 0x400;   // room for the longest search below
    // Target of a relative CALL/JMP whose 4-byte operand is at "operand"; nullptr if outside the driver
    auto follow = [&](u8* operand) -> u8* { u8* t = operand + 4 + *(int*)operand; return t > base && t < end ? t : nullptr; };

    // 1. Pool cleanup. One of the TLS callbacks consists of nothing but:
    //        if (reason == 0 || reason == DLL_THREAD_DETACH) poolCleanup(nullptr);
    IMAGE_DATA_DIRECTORY tls = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
    if (!tls.Size) return "no TLS callbacks";
    u8** callbacks = (u8**)((IMAGE_TLS_DIRECTORY*)(base + tls.VirtualAddress))->AddressOfCallBacks;
    int hits = 0;
    for (int i = 0; callbacks && i < 16 && callbacks[i]; i++) {
        u8* callback = callbacks[i];
        if (callback <= base || callback >= end) continue;
        if (!matches(callback, "85 d2 74 ? 83 fa 03 75 ? 33 c9 e9")) continue;
        found->poolCleanup = follow(callback + 12);
        hits++;
    }
    if (hits != 1) return "no pool cleanup in a TLS callback (drivers up to 591.74 are built differently)";
    if (!found->poolCleanup) return "the driver has already been modified by other software";
    // Confirm it by the first instructions of the function.
    if (!matches(found->poolCleanup, "40 53 57 41 56 48 83 ec 40 8b 3d ? ? ? ? 48 8b d9 41 be ? ? ? ? 48 85 c9 75"))
        return "pool cleanup code not recognised";

    // 2. Call to DllMain. The PE entry point ends with a jump to the C runtime's dispatcher ...
    u8* entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    u8* dispatcher = nullptr;
    for (int i = 0; i < 80 && !dispatcher; i++)
        if (matches(entry + i, "48 83 c4 20 5f e9")) dispatcher = follow(entry + i + 6);
    if (!dispatcher) return "entry point not recognised";
    // ... and the dispatcher contains: result = DllMain(module, reason, reserved); ... if (reason == 1 ...
    hits = 0;
    for (int i = 0; i < 0x180; i++) {
        if (!matches(dispatcher + i, "4c 8b c6 8b d7 49 8b ce e8 ? ? ? ? 8b d8 89 44 24 30 83 ff 01 75")) continue;
        found->callSite = dispatcher + i + 8;
        found->dllMain = follow(dispatcher + i + 9);
        hits++;
    }
    return hits == 1 && found->dllMain ? nullptr : "call to DllMain not recognised";
}

// ---------------------------------------------------------------------------------------
// The fix itself
// ---------------------------------------------------------------------------------------
static BOOL WINAPI dllMainWithCleanup(HMODULE module, DWORD reason, void* reserved) {
    BOOL result = driverDllMain(module, reason, reserved);
    // The driver has now made its last allocation on this thread. If that created a second
    // pool, this frees it. If there is no pool, the function returns without doing anything.
    if (reason == DLL_THREAD_DETACH) driverPoolCleanup(nullptr);
    return result;
}

// Writes the new 4-byte target of the CALL.
//
// If the driver is already running, all other threads are stopped for the write. We are called
// from DllMain and so hold the loader lock, which an exiting thread needs as well: no thread
// should be at this instruction anyway. Stopping them is a second safeguard.
//
// Important: a stopped thread may own the heap lock or any other lock. Between the first
// SuspendThread and the last ResumeThread nothing may allocate, print or wait for a lock.
static bool writeCallTarget(u8* operand, int value, bool driverRunning, int* stoppedThreads) {
    static HANDLE threads[4096];
    int count = 0;
    *stoppedThreads = 0;

    if (driverRunning) {
        // Collect the handles first, while everything still runs.
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return false;
        bool tooMany = false;
        THREADENTRY32 entry = {sizeof entry};
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
            if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
            if (count == 4096) { tooMany = true; break; }
            HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, entry.th32ThreadID);
            if (thread) threads[count++] = thread;
        }
        CloseHandle(snapshot);
        if (tooMany) { while (count) CloseHandle(threads[--count]); return false; }
    }

    bool done = false;
    for (int attempt = 0; attempt < 20 && !done; attempt++) {
        if (attempt) Sleep(1);
        bool inTheWay = false;
        int stopped = 0;
        for (int i = 0; i < count; i++) {
            if (SuspendThread(threads[i]) == (DWORD)-1) {   // has exited meanwhile: drop it
                CloseHandle(threads[i]);
                threads[i--] = threads[--count];
                continue;
            }
            stopped++;
            // SuspendThread only requests the stop; GetThreadContext waits until it has happened.
            alignas(16) CONTEXT context;
            context.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(threads[i], &context) && context.Rip >= (DWORD64)operand && context.Rip < (DWORD64)(operand + 4)) inTheWay = true;
        }
        if (!inTheWay) {
            *(volatile int*)operand = value;
            FlushInstructionCache(GetCurrentProcess(), operand, 4);
            done = true;
        }
        for (int i = 0; i < count; i++) ResumeThread(threads[i]);
        *stoppedThreads = stopped;
    }
    for (int i = 0; i < count; i++) CloseHandle(threads[i]);
    return done;
}

static void installFix(u8* driver, bool driverRunning) {
    char version[32], text[300];
    driverVersion((HMODULE)driver, version, sizeof version);

    Places place = {};
    if (const char* reason = findPlaces(driver, &place)) {
        sprintf_s(text, "driver %s: NOT installed, driver left untouched: %s", version, reason);
        return say(text);
    }
    driverDllMain = (DllMainFn)place.dllMain;
    driverPoolCleanup = (PoolCleanupFn)place.poolCleanup;

    // A CALL reaches 2 GB at most and our DLL may be further away than that. So place a small
    // jump to dllMainWithCleanup below the driver:   jmp qword ptr [rip+0]; <8-byte address>
    u8* jump = nullptr;
    for (u8* at = driver - 0x10000; !jump && at > driver - 0x70000000; at -= 0x10000)
        jump = (u8*)VirtualAlloc(at, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD old;
    bool ok = jump != nullptr;
    if (ok) {
        const u8 code[6] = {0xff, 0x25, 0, 0, 0, 0};
        void* target = (void*)dllMainWithCleanup;
        memcpy(jump, code, 6);
        memcpy(jump + 6, &target, 8);
        ok = VirtualProtect(jump, 4096, PAGE_EXECUTE_READ, &old) && VirtualProtect(place.callSite, 5, PAGE_EXECUTE_READWRITE, &old);
    }
    int stopped = 0;
    if (ok) {
        ok = writeCallTarget(place.callSite + 1, (int)(jump - (place.callSite + 5)), driverRunning, &stopped);
        VirtualProtect(place.callSite, 5, old, &old);
    }
    if (!ok) {
        sprintf_s(text, "driver %s: NOT installed, the code could not be changed safely", version);
        return say(text);
    }
    char late[80] = "";
    if (driverRunning) sprintf_s(late, " late, %d running threads stopped briefly", stopped);
    sprintf_s(text, "driver %s: INSTALLED%s (call at +%llx, pool cleanup at +%llx)", version, late,
              (unsigned long long)(place.callSite - driver), (unsigned long long)(place.poolCleanup - driver));
    say(text);
}

// ---------------------------------------------------------------------------------------
// Noticing the driver. Windows reports every DLL right after mapping it, before its code runs.
// ---------------------------------------------------------------------------------------
struct UnicodeString { USHORT length, maximum; wchar_t* text; };
struct DllNotification { ULONG flags; const UnicodeString* fullName; const UnicodeString* baseName; void* base; ULONG size; };
typedef void(CALLBACK* DllNotificationFn)(ULONG reason, const DllNotification*, void*);
typedef LONG(NTAPI* RegisterFn)(ULONG, DllNotificationFn, void*, void**);

static const wchar_t DRIVER[] = L"nvoglv64.dll";
static SRWLOCK lock = SRWLOCK_INIT;
static u8* handledDriver;

static void handleDriver(u8* driver, bool running) {
    AcquireSRWLockExclusive(&lock);
    if (handledDriver != driver) { handledDriver = driver; installFix(driver, running); }
    ReleaseSRWLockExclusive(&lock);
}

static void CALLBACK onDllNotification(ULONG reason, const DllNotification* dll, void*) {
    const size_t chars = wcslen(DRIVER);
    if (dll->baseName->length != chars * 2 || _wcsnicmp(dll->baseName->text, DRIVER, chars)) return;
    if (reason == 1) return handleDriver((u8*)dll->base, false);   // 1 = loaded
    AcquireSRWLockExclusive(&lock);                                // 2 = unloaded
    if (handledDriver == dll->base) handledDriver = nullptr;
    ReleaseSRWLockExclusive(&lock);
}

BOOL WINAPI DllMain(HMODULE module, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    thisDll = module;
    // The driver will call into this DLL from now on, so it must never be unloaded.
    HMODULE pinned;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (char*)&onDllNotification, &pinned);

    static void* cookie;
    auto registerNotification = (RegisterFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "LdrRegisterDllNotification");
    bool watching = registerNotification && registerNotification(0, onDllNotification, nullptr, &cookie) == 0;
    say(watching ? "loaded, waiting for the NVIDIA OpenGL driver" : "loaded, but cannot watch for the driver");

    // Already there: we were loaded late.
    if (HMODULE driver = GetModuleHandleW(DRIVER)) handleDriver((u8*)driver, true);
    return TRUE;
}
