# Platform Resource Budget — Silver Lantern

_Baseline: bd432e2 / ce2d1c8. Revised 2026-12-01: the memory rows below are replaced by the
evidence-derived map in `docs/MEMORY_ARCHITECTURE.md`; the old reserve rows are kept only as
a record of the retired warm-restart proposal._

**2026-12-01, measured offline (SL-023):** the requirement rows in this file are superseded by
`docs/OFFLINE_RESOURCES.md` and `docs/OFFLINE_RESOURCE_REPORT.json`, which separate the
product (103,680 B linked closure text, 5,152 B portable bss + product instances), the
emulated platform (8,100 B linked text, 148,384 B device state), the harness (9,737 B text,
44,144 B state) and the C library. The tables below are the retired framing; the numbers in
them must not be used for a fit decision.

## Memory regions (EOS 30D, fw 1.0.6) — normal operation

Derived from `item1_MAIN_FIRMWARE.bin` by `tools/memory_map_check.py`, which also checks
`runtime/sl_30d_memmap.h` against the image. **No row is spare memory.**

| Region | Range | Size | Owner |
|---|---|---|---|
| RAM image `.data` | `[0x00001900, 0x0000EEF0)` | `0xD5F0` | Canon image |
| RAM image `.bss` | `[0x0000EEF0, 0x0002CE70)` | `0x1DF80` | Canon image |
| VxWorks system partition | `[0x0002CE70, 0x00180000)` | `0x153190` | VxWorks (kernel objects, Canon task stacks) |
| App-init buffer A | `[0x00180000, 0x001C0000)` | `0x40000` | Canon app-init service `0xFFB1F238` |
| App-init buffer B | `[0x001C0000, 0x00200000)` | `0x40000` | same |
| Canon application heap | `[0x00200000, 0x00800000)` | `0x600000` | Canon (`../Memory/Memory.c`; alloc `0xFFB17F1C`, free `0xFFB17F38`) |
| `0x00800000` and above | — | — | not attributed for normal operation |

## Constraints

- **There is no granted Silver Lantern range in normal operation.** The 8 KB
  `[0x0017E000, 0x00180000)` row that used to be here was created by patching `kernelInit`'s
  `memPoolEnd` in `payload/runtime/boot.c`, i.e. it removes memory from Canon's kernel pool.
  It belongs to the warm-restart path that was exercised twice and did not reach normal
  operation (`docs/VOLATILE_COEXISTENCE.md` §3), and other documents state it as 64 KB at
  `[0x00170000, 0x00180000)`; those figures are not reconciled and none is an ownership fact.
- A resident application may only use a range it has been granted. Asking Canon's heap at run
  time (`0xFFB17F1C`) fails closed with `NULL`, but its free capacity is unmeasured (R-28).
- Canon's heap free is **not** fail-closed: a foreign or misaligned block asserts. Release
  exactly what was allocated.

## Resource budget (measured on the host and cross-checked on ARM)

**Superseded 2026-12-01 by `docs/OFFLINE_RESOURCES.md`.** The table is kept as the retired
framing; the measured requirements are:

| Item | Requirement (measured) | Source |
|---|---|---|
| Session arena (menu-only configuration) | **9,664 B** | `runtime/sl_runtime.c`; `tools/resource_probe.c` |
| PPM job, `w=3504` | **264,376 B**; with session 274,040 B | same |
| PPM job, `w=3596` | **271,304 B**; with session 280,968 B | same |
| CR2 job, `w=3596` (30D fixture) | **295,832 B**; with session 305,496 B | same |
| PPM job, `w=8192` (largest accepted) | **611,288 B**; with session 620,952 B | same |
| Product static state | 5,152 B portable bss + product instances = **12,760 B** | linked attribution |
| Product code (linked closure) | **103,680 B** text, 0 B data | `arm_alpha_build.py` |
| Worst static stack chain | **2,168 B** lower bound (platform/libc frames excluded) | `.su` + call graph |
| Emulated platform (never ships) | 8,100 B text, **148,384 B** device state | memory attribution |
| Harness (never ships) | 9,737 B text, 44,144 B state | memory attribution |

The figures above are requirements to be granted, not an allocation, and they say nothing
about free memory on a camera (`docs/MEMORY_ARCHITECTURE.md` §4).

The earlier "≤ 8 KB image + ≤ 64 KB heap" target is superseded: it cannot hold one
full-width job. The emulated adapter's 64 KB reserve (`SL_30D_EMU_RESERVE_MAX`) is kept as
the offline service's small, labelled reserve and is not a camera budget.

- CPU: extension task at priority 30 under the emulated policy; no hardware measurement.
- Storage: writes only new files (`A:/SL_*.EXT`); never overwrite Canon files.
- Display: only through the GUI context handed to the adapter; the framebuffer address is
  runtime-set and is not attributed.

## Acceptance criteria for stable coexistence (M4)

A warm-restart test passes **only** if all of:
1. Camera reaches normal shooting screen (not frozen menu).
2. Shutter, dial, and menu navigation responsive.
3. A capture file (CR2 or JPEG) written and readable.
4. Clean recovery (battery removal → normal boot, still 1.0.6).
5. Cause of prior failure documented with measured evidence (LED-encoded diagnostics).
6. No persistent state change (no bootflag, no NVRAM write) unless explicitly authorized (M4).

Until then: `[EXEC]` scoped to volatile diagnostic only; no bootflag/NVRAM (R-01).
