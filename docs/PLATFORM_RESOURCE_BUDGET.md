# Platform Resource Budget — Silver Lantern (Thread A)

> **Context note, 2026-12-01.** Two different load contexts appear in this document and must not be
> quoted as one budget. The 8 KB reserve at `[0x0017E000, 0x00180000)` belongs to the **abandoned
> resident (cache-hook) build**, subtracted from the VxWorks pool top for route D. The **only
> working context** is route A, where the bootloader loads the whole FIR at `0x00800000` and
> Silver Lantern's code runs from `0x00800030` inside Canon's flasher image. Neither context has a
> proven allocator, and the portable runtime needs ~232 KB for a RAW job (R-24).
> See `docs/PLATFORM_CAPABILITY_MATRIX.md` §3.1.

Baseline: bd432e2 / ce2d1c8. All values from `docs/RUNTIME_FAILURE_DIAGNOSIS.md` §4.

## Memory regions (EOS 30D, fw 1.0.6)

| Region | Range | Size | Owner |
|---|---|---|---|
| VxWorks kernel pool | [0x0002CE70, 0x00180000) | ≈ 1.39 MB | VxWorks (kernel tasks, stacks, queues) |
| Silver Lantern reserve | [0x0017E000, 0x00180000) | 8 KB | Our image (code + data + bss) |
| VxWorks pool available | [0x0002CE70, 0x0017E000) | ≈ 1.38 MB | VxWorks after reserve |
| Canon heap / image buffers | [0x00200000, 0x00800000) | ≈ 6.0 MB | Canon firmware (allocations, image buffers) |
| Image buffers (uncached) | [0x00800000, ...) | — | Canon (CR2/JPEG buffers, 0x10800000 uncached) |
| Our image (loaded) | [0x0017E000, 0x00180000) | ≤ 8 KB | Silver Lantern (must fit; size guard enforces) |

## Constraints
- Extension image **must not exceed 8 KB** (link.ld reserve). Size guard in build.sh enforces this.
- VxWorks pool is only ~1.39 MB. Any reservation reduces it. The 8 KB reserve removes 0.6%.
- Canon heap (6 MB) is separate and larger; but we do not allocate from it (no Canon malloc hook yet).
- No dynamic allocation on the camera yet (`platform_malloc` unimplemented). All extension state must fit in the 8 KB image or be statically allocated in Canon heap (future).

## Resource budgets (targets, unmeasured on hardware)
- Extension RAM: ≤ 8 KB (image) + ≤ 64 KB (future Canon-heap allocation, TBD).
- CPU: extension task at prio 0x19 (mid-range); must not starve Canon's input/menu tasks.
- Storage: writes only new files (A:/SL_*.EXT); never overwrite Canon files.
- Display: 320×240 preview buffer unknown location; must not write outside confirmed framebuffer.

## Acceptance criteria for stable coexistence (M4)
A warm-restart test passes **only** if all of:
1. Camera reaches normal shooting screen (not frozen menu).
2. Shutter, dial, and menu navigation responsive.
3. A capture file (CR2 or JPEG) written and readable.
4. Clean recovery (battery removal → normal boot, still 1.0.6).
5. Cause of prior failure documented with measured evidence (LED-encoded diagnostics).
6. No persistent state change (no bootflag, no NVRAM write) unless explicitly authorized (M4).

Until then: `[EXEC]` scoped to volatile diagnostic only; no bootflag/NVRAM (R-01).