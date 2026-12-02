# MinHook (Modified Fork)

This directory contains a modified copy of [MinHook](https://github.com/TsudaKageyu/minhook) (BSD 2-Clause License, see [`LICENSE.txt`](LICENSE.txt)).

## Modifications Over Upstream

To support reliable hooking in heavily fragmented 64-bit processes (such as Unity IL2CPP `GameAssembly.dll`), the following changes were made on top of upstream MinHook:

1. **Buffer Preallocation API (`include/MinHook.h`, `src/hook.c`, `src/buffer.h`, `src/buffer.c`)**
   - Added `MH_PreallocateBuffers(LPVOID pOrigin, UINT blockCount)` / `PreallocateBuffers(...)` to reserve trampoline memory blocks near `pOrigin` in advance (`PREALLOC_PRIMARY_RANGE = 0x30000000`, `PREALLOC_FALLBACK_RANGE = 0x60000000`).
   - Added `isPreallocated` on `MEMORY_BLOCK` so preallocated blocks remain pinned when `usedCount` drops to `0` in `FreeBuffer()`, until `UninitializeBuffer()` runs.
2. **Extended x64 Search Fallback Range (`src/buffer.c`)**
   - When `GetMemoryBlock()` cannot allocate within the default `MAX_MEMORY_RANGE` (`0x40000000`, 1024 MB), it falls back to `MAX_EXTENDED_MEMORY_RANGE` (`0x70000000`, 1792 MB).
3. **RIP-Relative `disp32` Overflow Guard (`src/trampoline.c`)**
   - In `CreateTrampolineFunction()`, relocating `disp32` operands now checks the 64-bit signed delta against `[INT_MIN, INT_MAX]` and returns `FALSE` instead of silently truncating out-of-range offsets.
