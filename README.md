# Second Pool: per-thread memory leak at thread exit in the NVIDIA OpenGL driver (Windows)

Every thread that uses OpenGL and then exits leaves about **1.2 MB** of private memory behind in the process, even if it has released its context, textures and window. The driver frees the thread's memory pool at thread exit and then allocates again, which creates a second pool that nothing frees.

| | |
|---|---|
| Component | `nvoglv64.dll`, NVIDIA OpenGL driver, Windows x64 |
| Impact | Unbounded growth of private memory in programs that use OpenGL from short-lived threads |
| Reproducible | Always, about one minute |
| Workarounds | Yes, see below |

## Driver versions

| Driver | Thread's pool is freed in | Driver's `malloc` uses | Second pool |
|---|---|---|---|
| 581.57 – 591.86 (581.80 *) | FLS callback | Windows heap | no |
| 595.71 – 596.49 | TLS callback | Windows heap | no |
| **610.47 – 621.47** (621.47 *) | TLS callback | thread's pool | **yes** |

\* tested version. The other releases are classified from their code, 25 in total: [analysis/README.md](analysis/README.md). The crash dump described below is from 610.62.

## Steps to reproduce

Run `bin\repro\second_pool_repro.exe`. To build it yourself, run `repro\build.cmd` (Visual Studio with C++ tools).

It starts 300 threads one after another. Each creates a context, draws with 50 small textures, deletes everything and exits. Details: [repro/README.md](repro/README.md).

**Expected:** private memory stays flat once the first threads have run.

**Actual:** it grows by the same amount with every thread.

| Environment | KB per thread |
|---|---|
| 621.47, GeForce RTX 4070 Ti, Windows 11 (build 26300) | 1088 – 1231 |
| 581.80, GeForce RTX 3060, Windows 10 (build 19045) | 3 – 19 |
| 621.47, same work without new threads | 6 – 41 |

## Analysis

The driver contains a copy of the mimalloc allocator, which gives each thread its own pool. When a thread exits:

1. Windows calls the driver's **TLS callback**. It frees the thread's pool.
2. Windows calls the driver's **`DllMain(DLL_THREAD_DETACH)`**. The driver allocates again on the same thread. Since 610.47 its `malloc` uses the pool, so the allocator creates a **second pool**.
3. The thread is gone. The cleanup for it has already run, so the second pool stays until the process ends.

On 621.47, 300 of 300 threads had no pool when `DllMain` started and had one when it returned. Calling the driver's own cleanup once more after `DllMain` brings the growth down to 0.0 – 0.2 KB per thread.

## How it looks in a real program

The starting point was a crash dump of a long-running rendering application on 610.62, taken after almost 8 days:

- 48.9 GB dump, 32.7 GB of it in the driver's pools. The normal Windows heap held only 0.45 GB.
- 22,816 pools with a median size of 1,472 KB, nearly all from threads that no longer existed. About one more every 30 seconds.
- More than 900,000 texture objects in those pools, almost all already deleted. At first sight this looks like a texture leak, but the textures are only what the pools happen to contain.

## Workarounds

- **In the application:** keep OpenGL threads alive and reuse them, for example with a fixed render thread. Growth is per exited thread, not per context, texture or frame.
- **In memory:** a small DLL adds the missing cleanup call to the running process. Growth drops to 0.0 – 0.2 KB per thread on 621.47. See [fix/README.md](fix/README.md).

## Possible correction in the driver

Any one of these would avoid the second pool:

- free the thread's pool after the last allocation of `DLL_THREAD_DETACH`, or repeat the cleanup there;
- avoid pool allocations on a thread whose pool has already been freed.

Up to 596.49 the driver's `malloc` used the Windows heap. Newer drivers still have an internal switch for that. With the pool switched off in memory, growth on 621.47 was 15.7, then 0.1 KB per thread. The switch is read from the undocumented setting `0x20AFAFD7`, which NvAPI does not allow applications to write (`NVAPI_INVALID_USER_PRIVILEGE`, also as administrator).

## Related reports

- [Memory leak using 2D textures on current NVIDIA drivers](https://forums.developer.nvidia.com/t/memory-leak-using-2d-textures-on-current-nvidia-drivers/338251) (similar symptoms, possibly the same cause)

## Contents

- [`repro/`](repro/README.md): stand-alone reproduction and details about the bug
- [`analysis/`](analysis/README.md): comparison of 25 driver releases, and a script that checks a driver file
- [`fix/`](fix/README.md): what has to change, how it is located in the driver, and the in-memory workaround
- `bin/`: prebuilt programs (x64, Windows 10 and later, unsigned) with their checksums in `SHA256SUMS`

This is an independent report, not affiliated with NVIDIA. No NVIDIA files are included. Product names belong to their owners.

The code is available under the [MIT License](LICENSE).
