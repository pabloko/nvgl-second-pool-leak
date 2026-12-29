# Analysis: which drivers are affected, and why

This compares the code of 25 driver releases, from 581.57 (October 2025) to 621.47 (December 2026).

**Result:** what decides is where the driver's `malloc` gets its memory. From **610.47** on it comes from the thread's pool, and the second pool appears. The change of the cleanup from FLS to TLS came earlier and is not enough on its own.

| Drivers | Thread's pool is freed in | Driver's `malloc` uses | Second pool |
|---|---|---|---|
| 581.57 – 591.86 | FLS callback | Windows heap | no |
| 595.71 – 596.49 | TLS callback | Windows heap | no |
| **610.47 – 621.47** | TLS callback | **thread's pool** | **yes** |

## 1. When the pool is freed

Up to 591.86 the driver registers the pool cleanup as an FLS callback. From 595.71 it is a TLS callback.

Both run before `DllMain(DLL_THREAD_DETACH)`, so in all of these drivers anything that `DllMain` allocates comes too late for the cleanup. The change from FLS to TLS does not explain the leak.

## 2. Where `malloc` gets its memory

The driver does not call an allocator directly. Its `malloc`, `calloc`, `realloc` and `free` go through a table of four function pointers:

```
mov  rax, [table]        table + 0 malloc, + 8 calloc, + 16 realloc, + 24 free
jmp  rax
```

| Drivers | Where the table points |
|---|---|
| up to 596.49 | Windows heap (`GlobalAlloc`). No code changes it. |
| 610.47, 610.62 | the thread's pool, already in the file |
| from 610.74 | Windows heap in the file. At start the driver reads setting `0x20AFAFD7`, default 1, and switches to the pool. |

The code that runs at thread exit is nearly the same in all of these drivers, and what it allocates goes through this table. With the Windows heap that is an ordinary block. With the pool, a thread whose pool has just been freed gets a new one, and nothing frees it.

One such allocation is easy to see: `DllMain` can add a 16-byte record with the thread's number to a list. With this record switched on, and the DLL loaded without a graphics card, the driver's own exit code gives:

| Drivers | KB per thread |
|---|---|
| 581.57 – 596.49 | 0.0 – 0.2 |
| 610.47 – 621.47 | 72.5 |

A thread that has used OpenGL leaves more, about 1.2 MB on 621.47 (see [repro/README.md](../repro/README.md)).

## 3. What is not the cause

- **Freeing memory after the cleanup.** This does not create a pool: 0.0 KB per thread.
- **C++ `new`.** It uses the pool in older and newer drivers alike, but on 581.80 threads that use OpenGL never call it, and their pool pointer stays empty.

## Check a driver yourself

[classify_driver.py](classify_driver.py) reads the DLL and looks for both the kind of cleanup and the target of `malloc`. It runs nothing and needs only Python 3.8 or later.

```
python classify_driver.py nvoglv64.dll
```

The installed DLL is in a folder starting with `nv` under `C:\Windows\System32\DriverStore\FileRepository`. To take it from an NVIDIA installer without installing, open it with 7-Zip and extract `Display.Driver\nvoglv64.dll`. If it is stored compressed as `nvoglv64.dl_`, 7-Zip opens that too.

If a pattern does not match, the script says so instead of guessing.

## All releases

| Driver | Cleanup | `malloc` | Second pool |
|---|---|---|---|
| 581.57 | FLS | Windows heap | no |
| 581.80 * | FLS | Windows heap | no |
| 591.44 | FLS | Windows heap | no |
| 591.59 | FLS | Windows heap | no |
| 591.74 | FLS | Windows heap | no |
| 591.86 | FLS | Windows heap | no |
| 595.71 | TLS | Windows heap | no |
| 595.79 | TLS | Windows heap | no |
| 595.97 | TLS | Windows heap | no |
| 596.21 | TLS | Windows heap | no |
| 596.36 | TLS | Windows heap | no |
| 596.49 | TLS | Windows heap | no |
| 610.47 | TLS | pool | **yes** |
| 610.62 | TLS | pool | **yes** |
| 610.74 | TLS | pool | **yes** |
| 610.88 | TLS | pool | **yes** |
| 616.56 | TLS | pool | **yes** |
| 616.64 | TLS | pool | **yes** |
| 616.92 | TLS | pool | **yes** |
| 617.14 | TLS | pool | **yes** |
| 617.42 | TLS | pool | **yes** |
| 621.01 | TLS | pool | **yes** |
| 621.14 | TLS | pool | **yes** |
| 621.40 | TLS | pool | **yes** |
| 621.47 * | TLS | pool | **yes** |

\* tested version. The others are classified from their code.

The places used by the workaround are listed in [fix/README.md](../fix/README.md).
