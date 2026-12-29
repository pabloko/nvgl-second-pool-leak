# Reproduction

One C++ file without dependencies: [second_pool_repro.cpp](second_pool_repro.cpp).

Prebuilt: `..\bin\repro\second_pool_repro.exe`. From source:

```
build.cmd
build\second_pool_repro.exe
```

`run_all.cmd` uses your own build if there is one, otherwise the prebuilt program. It runs every case below, about a minute in total.

## What it does

Each round is one thread:

1. create a window and an OpenGL context that shares with a parent context;
2. create, draw with and delete 50 textures of 14 x 19 pixels;
3. release and delete the context, destroy the window;
4. exit. The main thread waits for it, so only one runs at a time.

The first third of the rounds is warm-up. The growth of private memory is then measured separately over the second and the last third. A leak shows the same rate in both, while caches level off.

```
LEAK: 1225.4 then 1187.0 KB per thread (300 rounds, 0 errors)
```

Exit code: 0 flat, 1 leak, 2 the program could not run properly.

## Cases

KB per thread, second and last third of 300 rounds:

| Case | Option | 581.80 | 621.47 |
|---|---|---|---|
| Same work, no new threads | `--no-threads` | 41 / 6 | 41 / 6 |
| Thread cleans up everything | | 3 / 19 | **1156 / 1211** |
| Textures deleted by another thread | `--delete-outside` | 2 / 17 | **1356 / 1365** |
| One context handed from thread to thread | `--reuse-context` | 8 / -4 | **1144 / 1165** |
| Both | both options | 8 / 6 | **1324 / 1266** |

What this shows:

- **The thread is what matters.** The same OpenGL work on one thread stays flat, and a single reused context still leaks.
- **It is not missing cleanup.** The thread that deletes everything leaks as well.
- Textures deleted later by another thread add a little to each pool.

## What happens at thread exit

The order in which Windows calls into a DLL when a thread ends is fixed: first the TLS callbacks, then the entry point with `DLL_THREAD_DETACH`. For the affected drivers this means:

```
application thread returns
 └─ Windows: LdrShutdownThread
     ├─ driver TLS callback
     │    └─ pool cleanup(NULL)            pool 1 is freed
     └─ driver entry point → DllMain(DLL_THREAD_DETACH)
          └─ driver allocates memory       pool 2 is created
thread is gone                             pool 2 is never freed
```

State of the thread's pool on 621.47, for 300 threads:

| Moment | Threads with a live pool |
|---|---|
| Application code has finished | 300 |
| Entering the driver's `DllMain` | 0 |
| Leaving the driver's `DllMain` | **300** |

Two more observations fit this:

- Calling the cleanup from the application thread as its last step does not help (1087 / 1216 KB per thread), because it also runs before `DllMain`.
- In the crash dump the internal pool numbers advance by 2 for each leaked pool: one that was freed, one that was left.

## Why 581.80 behaves differently

In 581.80 application threads that use OpenGL never get a pool: their thread-local pool pointer stays empty from start to exit. In 621.47 the driver's `malloc` goes to the pool by default. This changed in 610.47; see [analysis/README.md](../analysis/README.md).

## Recognising it in another program

- Private memory grows in steps of 1 to 1.5 MB, one for each finished thread that used OpenGL.
- The Windows heaps stay small. The memory is in `VirtualAlloc` regions that belong to no heap.
- Handles, contexts and live textures stay constant.
- Growth stops when the program stops ending OpenGL threads.
