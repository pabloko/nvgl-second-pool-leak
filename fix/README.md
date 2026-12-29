# Fix

`version.dll` adds the missing cleanup call to the driver in the memory of one program. It is prebuilt in `..\bin\fix\`. To build it yourself, run `build.cmd` (Visual Studio with C++ tools); the file goes to `build\`.

| 621.47 * | KB per thread, second and last third |
|---|---|
| Without `version.dll` | 1225 / 1187 |
| With `version.dll` | **0.1 / 0.2** |
| With `version.dll`, loaded while OpenGL is already running | **0.2 / 0.0** |

This is a stopgap until the driver itself changes.

## What has to change

The cleanup runs too early. It has to run once more, after the driver's `DllMain`:

```cpp
BOOL WINAPI dllMainWithCleanup(HMODULE module, DWORD reason, void* reserved) {
    BOOL result = driverDllMain(module, reason, reserved);      // may create a second pool
    if (reason == DLL_THREAD_DETACH) driverPoolCleanup(NULL);   // frees it, or does nothing
    return result;
}
```

`driverPoolCleanup` is the function that the driver already calls from its TLS callback. With `NULL` it handles the calling thread, and it returns at once if that thread has no pool.

## Patterns: how the places are found

There is no list of offsets. Both places follow from the structure of the DLL, and each must match exactly once. Otherwise the driver is left untouched. `?` is any byte.

### 1. Pool cleanup

PE header → TLS directory → list of callbacks. One callback is just this:

```
85 d2            test edx, edx        reason == 0 ?
74 ?             je   cleanup
83 fa 03         cmp  edx, 3          reason == DLL_THREAD_DETACH ?
75 ?             jne  return
33 c9            xor  ecx, ecx        argument = NULL
e9 ? ? ? ?       jmp  poolCleanup     <- target
```

The start of the target is checked as well:

```
40 53 57 41 56 48 83 ec 40       push rbx / push rdi / push r14 / sub rsp, 40h
8b 3d ? ? ? ?                    mov  edi, [global]
48 8b d9                         mov  rbx, rcx
41 be ? ? ? ?                    mov  r14d, constant
48 85 c9 75                      test rcx, rcx / jne
```

### 2. Call to `DllMain`

PE header → entry point. This is the C runtime's standard start-up function, which ends in a jump to its dispatcher:

```
48 83 c4 20      add  rsp, 20h
5f               pop  rdi
e9 ? ? ? ?       jmp  dllmain_dispatch
```

Within the first 0x180 bytes of the dispatcher:

```
4c 8b c6         mov  r8, rsi         reserved
8b d7            mov  edx, edi        reason
49 8b ce         mov  rcx, r14        module
e8 ? ? ? ?       call DllMain         <- the only instruction that is changed
8b d8            mov  ebx, eax
89 44 24 30      mov  [rsp+30h], eax
83 ff 01 75      cmp  edi, 1 / jne
```

### Results

| Driver | Call to `DllMain` | `DllMain` | Pool cleanup |
|---|---|---|---|
| 581.57 – 591.86 (581.80 *) | no match | – | – |
| 595.71 | +0x109226e | +0xa3ba20 | +0xa97360 |
| 595.79 | +0x109249e | +0xa3bad0 | +0xa97450 |
| 595.97 | +0x10924fe | +0xa3bad0 | +0xa97450 |
| 596.21 | +0x109250e | +0xa3bad0 | +0xa97450 |
| 596.36 | +0x109270e | +0xa3bc60 | +0xa975e0 |
| 596.49 | +0x109270e | +0xa3bc60 | +0xa975e0 |
| 610.47 | +0x1099fbe | +0xa407d0 | +0xa9df60 |
| 610.62 | +0x1099f8e | +0xa407a0 | +0xa9df30 |
| 610.74 | +0x1099ece | +0xa40860 | +0xa9dde0 |
| 610.88 | +0x109a07e | +0xa40820 | +0xa9ddf0 |
| 616.56 | +0x107d5ce | +0xa22240 | +0xa7f2d0 |
| 616.64 | +0x107d5ce | +0xa22240 | +0xa7f2d0 |
| 616.92 | +0x107d77e | +0xa22240 | +0xa7f2d0 |
| 617.14 | +0x107d7de | +0xa22240 | +0xa7f2d0 |
| 617.42 | +0x107dace | +0xa22220 | +0xa7f2b0 |
| 621.01 | +0x10a53ae | +0xa3ec30 | +0xa9bef0 |
| 621.14 | +0x10a4fce | +0xa3ec30 | +0xa9bf00 |
| 621.40 | +0x10ad0de | +0xa3ecc0 | +0xa9bf90 |
| 621.47 * | +0x10aea7e | +0xa3ed70 | +0xa9c040 |

\* tested version

595.71 to 596.49 have the same structure, so the DLL installs there too. Their `malloc` uses the Windows heap, so there is no second pool to free, and the extra call returns at once. See [analysis/README.md](../analysis/README.md).

## `version.dll`

**Install:** copy it next to the program's `.exe`. It works for programs that load `VERSION.dll`, directly or through another DLL. The 17 functions of the real `version.dll` are passed on to Windows' own copy.

**Or load it yourself:** give it any name and call `LoadLibrary` with the full path, preferably before OpenGL is used.

**Remove:** close the program and delete the file.

It reports what it did on the console and in `version.log` next to the DLL:

```
[second-pool-fix] driver 621.47: INSTALLED (call at +10aea7e, pool cleanup at +a9c040)
```

How it works, in [second_pool_fix.cpp](second_pool_fix.cpp):

1. **Wait for the driver.** `LdrRegisterDllNotification` reports `nvoglv64.dll` after it is mapped and before any of its code runs.
2. **Find both places** as described above.
3. **Place a jump** within 2 GB of the driver, the reach of a `call`.
4. **Redirect the call** by writing its 4-byte operand.

If the driver is already running, the other threads are stopped while those 4 bytes are written, and the message says `INSTALLED late`. Memory that has already leaked is not recovered.

Things to know:

- It changes driver code in the memory of the process. Do not use it with software that checks for this, such as anti-cheat systems.
- The driver's files and its signature are not touched.
