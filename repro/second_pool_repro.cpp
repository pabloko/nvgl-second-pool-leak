// Second Pool: minimal reproduction.
//
// Starts short-lived threads one after another. Each thread uses OpenGL, cleans up
// everything it created and exits. Private memory of the process should stay flat.
// On affected NVIDIA drivers it grows by roughly 1.2 MB per thread.
//
// usage: second_pool_repro [threads] [options]          (default: 300 threads)
//   --no-threads      control: same OpenGL work, repeated on the main thread
//   --reuse-context   hand one context from thread to thread instead of creating one each
//   --delete-outside  textures are deleted by the main thread after the thread has exited
//   --load <dll>      load a DLL before OpenGL starts (for example the one from ../fix)
//   --load-late <dll> the same, once OpenGL is already running
//
// exit code: 0 = memory stays flat, 1 = leak, 2 = the test itself failed
#include <windows.h>
#include <psapi.h>
#include <GL/gl.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#pragma comment(lib, "opengl32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "user32")
#pragma comment(lib, "psapi")

// On laptops with two GPUs: ask for the NVIDIA one.
extern "C" __declspec(dllexport) DWORD NvOptimusEnablement = 1;

static const int    TEXTURES = 50;
static const double LEAK_KB_PER_THREAD = 200;   // flat runs stay well below, affected ones are near 1200

static bool noThreads, reuseContext, deleteOutside;
static int errors;

static HGLRC shareParent;   // never made current, so that any thread can share with it
static HWND reusedWindow;
static HGLRC reusedContext;
static GLuint textures[TEXTURES];

static void check(bool ok) { if (!ok) errors++; }

static HWND createGLWindow() {
    HWND window = CreateWindowA("STATIC", "second pool repro", WS_OVERLAPPEDWINDOW, 50, 50, 200, 200, nullptr, nullptr, nullptr, nullptr);
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR format = {sizeof format, 1};
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.cColorBits = 32;
    check(SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format));
    ReleaseDC(window, dc);
    return window;
}

static HGLRC createSharedContext(HDC dc) {
    HGLRC context = wglCreateContext(dc);
    check(context && wglShareLists(shareParent, context));
    return context;
}

// A little ordinary OpenGL work: create, draw with and delete some small textures.
static void useOpenGL() {
    static unsigned pixels[64 * 64];
    glEnable(GL_TEXTURE_2D);
    glGenTextures(TEXTURES, textures);
    for (GLuint texture : textures) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 14, 19, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBegin(GL_TRIANGLES);
        glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1);
        glEnd();
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    if (!deleteOutside) glDeleteTextures(TEXTURES, textures);
    glFinish();
    check(glGetError() == GL_NO_ERROR);
}

// One round: context up, OpenGL work, context down.
static DWORD WINAPI glThread(void*) {
    HWND window = reuseContext ? reusedWindow : createGLWindow();
    HDC dc = GetDC(window);
    HGLRC context = reuseContext ? reusedContext : createSharedContext(dc);
    check(wglMakeCurrent(dc, context));

    useOpenGL();

    // Complete cleanup. Nothing the application owns is left when the thread exits.
    check(wglMakeCurrent(nullptr, nullptr));
    ReleaseDC(window, dc);
    if (!reuseContext) {
        check(wglDeleteContext(context));
        check(DestroyWindow(window));
    }
    return 0;
    // <- The leak happens after this point, while Windows runs the driver's thread-exit code.
}

static double privateKB() {
    PROCESS_MEMORY_COUNTERS_EX memory = {sizeof memory};
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&memory, sizeof memory);
    return memory.PrivateUsage / 1024.0;
}

static void loadDll(const char* name) {
    char path[MAX_PATH];
    GetFullPathNameA(name, MAX_PATH, path, nullptr);
    if (!LoadLibraryA(path)) { printf("cannot load %s (error %lu)\n", path, GetLastError()); exit(2); }
}

int main(int argc, char** argv) {
    int rounds = 300;
    const char *load = nullptr, *loadLate = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-threads")) noThreads = true;
        else if (!strcmp(argv[i], "--reuse-context")) reuseContext = true;
        else if (!strcmp(argv[i], "--delete-outside")) deleteOutside = true;
        else if (!strcmp(argv[i], "--load") && i + 1 < argc) load = argv[++i];
        else if (!strcmp(argv[i], "--load-late") && i + 1 < argc) loadLate = argv[++i];
        else if (atoi(argv[i]) >= 30) rounds = atoi(argv[i]);
        else { printf("unknown option or fewer than 30 threads: %s\n", argv[i]); return 2; }
    }
    if (load) loadDll(load);

    HWND window = createGLWindow();
    HDC dc = GetDC(window);
    shareParent = wglCreateContext(dc);
    HGLRC mainContext = createSharedContext(dc);
    if (!wglMakeCurrent(dc, mainContext)) { puts("cannot create an OpenGL context"); return 2; }
    printf("%s | %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    if (!strstr((const char*)glGetString(GL_VENDOR), "NVIDIA")) puts("note: this is not the NVIDIA driver");
    if (loadLate) loadDll(loadLate);

    if (reuseContext) {
        reusedWindow = createGLWindow();
        HDC reusedDC = GetDC(reusedWindow);
        reusedContext = createSharedContext(reusedDC);
        ReleaseDC(reusedWindow, reusedDC);
    }

    // The first third only warms up caches. The other two are measured separately:
    // a real leak shows the same rate in both.
    const int third = rounds / 3;
    double start = 0, middle = 0;
    for (int i = 0; i < third * 3; i++) {
        if (i == third) start = privateKB();
        if (i == third * 2) middle = privateKB();

        if (noThreads) {
            glThread(nullptr);
            check(wglMakeCurrent(dc, mainContext));
        } else {
            HANDLE thread = CreateThread(nullptr, 0, glThread, nullptr, 0, nullptr);
            if (!thread) { puts("cannot create a thread"); return 2; }
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
        if (deleteOutside) {
            check(glIsTexture(textures[0]));   // proves that the textures really are shared
            glDeleteTextures(TEXTURES, textures);
            glFinish();
        }
        for (MSG message; PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageA(&message);
    }
    const double end = privateKB();
    const double second = (middle - start) / third, last = (end - middle) / third;
    const bool leak = second > LEAK_KB_PER_THREAD && last > LEAK_KB_PER_THREAD;

    printf("%s: %.1f then %.1f KB per %s (%d rounds, %d errors)\n", errors ? "TEST FAILED" : leak ? "LEAK" : "FLAT",
           second, last, noThreads ? "round" : "thread", third * 3, errors);
    fflush(stdout);
    return errors ? 2 : leak ? 1 : 0;
}
