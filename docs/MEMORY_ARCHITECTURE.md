# Normal-operation memory architecture (EOS 30D, firmware 1.0.6)

**Status:** `[RE]` map and allocator interfaces from Canon's image; `[SRC]` `[HOST]` for the
Silver Lantern side (adapter allocator fix, budget boundary, allocation churn). No camera
execution, no firmware change, no deployment.
**Date:** 2026-12-01
**Files:** `runtime/sl_30d_memmap.h`, `tools/memory_map_check.py`, `runtime/sl_30d.c`,
`runtime/test_30d.c`, `runtime/test_runtime.c`.

## 1. Question, method, and the rule

What memory does a **resident** Silver Lantern application have while the EOS 30D is in
*normal operation* — Canon's shooting application running, not the updater — and what must
it do to allocate and release it?

The rule this document is written under is negative: **no region is assumed unused.** A range
is described as Canon's until an owner and its use are shown, and a resident application gets
memory only from a range it has been explicitly granted. Every constant below is re-derived
from `item1_MAIN_FIRMWARE.bin` (ROM base `0xFF810000`) by `tools/memory_map_check.py` on
every run; the header `runtime/sl_30d_memmap.h` is checked against those derivations. The tool
reports `RESULT: PASS (9/9 facts, 17/17 controls rejected)` on 1.0.6, where each fact has a
one-word mutation that must make it fail.

Two contexts are kept apart throughout:

| Context | What runs | Memory owner |
|---|---|---|
| **Normal operation** (this document) | Canon's application: `usrRoot`, then the task set and the shooting GUI | Canon (VxWorks kernel pool, application heap) |
| **Updater** (existing documents) | Canon's flasher, entered from the menu | The flasher, with its own small heap ending at `0x200000` (`docs/CF_READONLY_ACCESS.md` §3.1) |

Facts established in the updater context do **not** carry over: `0x00200000` is the flasher's
heap top *and* the application heap's base, which is exactly the kind of coincidence that
makes a wrong assumption look right.

## 2. The map

| Range | Size | Owner | Evidence (all `[RE]`, re-derived each run) |
|---|---|---|---|
| `0x00000000`–`0x000018FF` | — | **Not attributed here** | Nothing in this investigation covers the first 6.25 KiB (vector/early-init area). No claim. |
| `0x00001900`–`0x0000EEF0` | `0xD5F0` (54,768 B) | RAM image `.data` | Cold-boot copy `0xFF8100BC(0xFFB58FD0 -> 0x1900, 0xD5F0)`; the destination and length are the image's own |
| `0x0000EEF0`–`0x0002CE70` | `0x1DF80` (122,752 B) | RAM image `.bss` | `usrInit` zeroes `[0xEEF0, 0x2CE70)` via `bzero 0xFFB3E6B8`, ending exactly at the pool start |
| `0x0002CE70`–`0x00180000` | `0x153190` (1,388,944 B) | **VxWorks system partition** | `kernelInit(usrRoot 0xFF810A10, stack 0x4000, pool start 0x2CE70, pool end sysMemTop())` at `0xFF810C28`; `sysMemTop()` = `0x180000` |
| `0x00180000`–`0x001C0000` | `0x40000` (262,144 B) | **App-init buffer A** | `0xFF811158` calls `0xFFB1F238` with `0x180000`, size `0x40000`, and `0x1C0000` |
| `0x001C0000`–`0x00200000` | `0x40000` (262,144 B) | **App-init buffer B** | Same call: the second base is the first plus the size, and it ends at the heap base |
| `0x00200000`–`0x00800000` | `0x600000` (6,291,456 B) | **Canon application heap** | `0xFF8112E4` calls `0xFFB17E84(0x200000, 0x800000)`, which converts to size `0x600000` and initialises a partition |
| `0x00800000` and above | — | **Not attributed here** | The FIR payload load address `0x00800000` belongs to the bootloader/flasher path. No normal-operation claim is made above it. |

Two consequences are worth stating plainly:

1. **The 1.39 MB "kernel pool" and the 6 MB "heap" are different universes.** The pool ends
   at `0x180000`; the heap starts at `0x200000`. Between them are two 256 KiB buffers that
   the application's own init is handed. A figure that adds them together describes no
   allocator that exists.
2. **`sysMemTop()` is boot data, not a constant.** `0xFF8103A0` caches the result in
   `0x1998` and, when `0x1994` is zero, uses `0x08000000` and the `-0x7E80000` cap
   (`+0xF8000000 +0x180000` mod 2^32). The booted `.data` image has **zero** in both words,
   so the pool ends at `0x180000`. If a different body or configuration changes `0x1994`,
   the pool end moves and every number here moves with it. The tool checks the image word, not
   just the code.

The framebuffer is deliberately absent: `GUI_CTX` carries the buffer base at run time
(`docs/handover/NATIVE_DISPLAY.md` §6.1), so there is no address to attribute. The adapter
uses only the context it is given (`runtime/sl_30d.c`).

## 3. Allocator interfaces

There are two allocator families in the image. They are not interchangeable, and a pointer
must go back to the family that produced it.

### 3.1 VxWorks system partition (kernel pool)

- Created by `kernelInit`, bounds `[0x2CE70, 0x180000)`.
- VxWorks 5.5.1 (`VxWorks5.5.1` string at `0xFFB2C4E0`; the ROM also contains `memPartAlloc`,
  `memPartFree`, `memPartRealloc` and `memPartShow` strings at `0xFFB31048`+) allocates kernel
  objects — TCBs, stacks, message queues — from the system partition. The 30D-specific
  evidence is the bounds and Canon's own `CreateTask(name, prio, stack, entry, arg)` call
  sites, which request stacks from `0x400` to `0x4000`
  (`docs/COEXISTENCE_ARCHITECTURE.md` K2).
- Nothing in Silver Lantern calls this allocator today, and the contract has no interface for
  it. It is recorded because the pool is the other large "free-looking" range, and it is not
  free: Canon's tasks live in it.

### 3.2 Canon application heap (`../Memory/Memory.c`)

| Operation | Entry | Behaviour |
|---|---|---|
| create | `0xFFB17E84(start, end)` -> `0xFFB18174(base, size)` | one partition over a range you already own; id stored at `0x0000DFA8`; `5` = failure |
| allocate | `0xFFB17F1C(bytes)` -> core `0xFFB18524(id, bytes)` | first-fit over a circular free list; block header 12 bytes below the returned pointer; request rounded to 4 bytes; **returns 0 when no block fits** (no assert) |
| free | `0xFFB17F38(block)` -> core `0xFFB186AC(id, block)` | coalesces; **asserts** (`../Memory/Memory.c`, lines 0x207/0x210) on a misaligned block, a block whose in-use bit is clear, or a partition-id mismatch. It does not return an error. |
| realloc | `0xFFB17EF8(block, bytes)` -> core `0xFFB182E8` | returns `7` for invalid arguments and `5` for sizes <= 0x13 |
| logged allocate | `0xFFB1E6B0(bytes)` (`AllocateMemory`) | formats the size and allocates from the same heap; used 278 times |

The heap is live from application init: the init call at `0xFF811158` reaches
`0xFFB1F238`, which allocates a `0x5C` control block through `0xFFB17F1C` and then calls
`0xFFB21360` (which allocates a further `0x18` bytes) before returning. It is also subdivided:
`../FileCache/FileCache.c` allocates `0x25800` and `0x15400` byte blocks through
`AllocateMemory` and initialises a partition in each (`0xFF940250`-`0xFF94028C`), and
`../PackMemory/PackHeap.c` and `../SharedBuffer` create their own pools the same way. Counts
in 1.0.6: **353** direct calls to the heap allocator, **278** to `AllocateMemory`, **10**
partition-creation sites, **704** frees.

What this means for a resident application:

- The interface to ask Canon for memory exists (`0xFFB17F1C` / `0xFFB1E6B0`), and it fails
  closed: allocation returns 0 rather than panicking. A resident application can therefore
  *test* its requirement by asking for the arenas it needs and releasing them again if any
  request fails — which is what the portable runtime's `arena_init` contract requires. It
  cannot learn the free total without consuming it.
- Freeing is **not** fail-closed. Freeing a block that is misaligned, whose in-use header bit
  is clear, or that belongs to a different partition ends in Canon's assert
  (`../Memory/Memory.c`, lines 0x207/0x210). A pointer from the kernel pool or from a
  different sub-heap is therefore a panic, not an error return. Ownership must be exact, so
  an adapter must record what it allocated and release only that.
- The allocator brackets its list walk with interrupt lock/unlock
  (`intCpuLock 0xFFB2CF80` / `intCpuUnlock 0xFFB2CF94`, which set and restore the CPSR I bit,
  reached through `0xFFB153D4`/`0xFFB153E0`), so allocation is a short critical section with
  interrupts disabled and cannot sleep. That makes it cheap enough for a resident
  application's task, but the error and assert paths are not interrupt-safe, and holding
  interrupts off is exactly what Canon's watchdog and capture paths must not wait for. Silver
  Lantern must allocate from task context only, never from the key interrupt
  (`docs/COEXISTENCE_ARCHITECTURE.md` R2, R4).
- There is **no documented reserve or quota**. Canon's heap has no interface that grants a
  range to a third party and no "reserved for the extension" area; any consumption reduces
  what Canon's own 353 call sites can get. Occupancy at the shooting screen is unknown and
  not measured by this work.

### 3.3 The 8 KB / 64 KB "reserve" is not normal-operation memory

`payload/runtime/boot.c` patches `kernelInit`'s `memPoolEnd` to `sysMemTop() - 8 KB` and links
a diagnostic image at `0x0017E000` inside the VxWorks pool
(`payload/runtime/link.ld`; `entry.S` says `0x00170000`, and `HARDWARE_MAP.md` records a
64 KB reduction — three different figures on the retired warm-restart path). That reserve:

- is carved out of **Canon's kernel pool**, i.e. it takes memory from Canon rather than being
  granted by Canon;
- belongs to the warm-restart mechanism that was exercised on hardware and did not reach
  normal operation (`docs/VOLATILE_COEXISTENCE.md` §3);
- has no meaning in normal operation, where nothing patches `memPoolEnd`.

`docs/PLATFORM_RESOURCE_BUDGET.md` is corrected accordingly: its "Silver Lantern reserve" row
is a boot-patched proposal on a retired path, not an ownership fact.

## 4. What a resident application may use today

**Nothing by grant.** There is no loader in Canon's application context
(`docs/COEXISTENCE_ARCHITECTURE.md` §6, R-24), no range handed to Silver Lantern, and no
measured free capacity in Canon's heap. The two credible acquisition paths are:

1. **Ask Canon's heap at run time** for the session and job arenas (`0xFFB17F1C`), and refuse
   to start when it returns 0. This uses an evidenced interface and fails closed, but it
   consumes Canon's memory with unknown headroom (R-28), and every release must return exactly
   that block to that allocator.
2. **Carve a range at boot** (the retired pool-patch idea) and give it to Silver Lantern. This
   is an intervention in Canon's kernel pool, i.e. it takes memory rather than receiving it,
   and it has no evidence of reaching normal operation.

Neither is authorized or proven. The portable runtime already encodes the right behaviour for
whichever path is chosen: `sl_rt_init` refuses to start when the platform reports
`allocator_mode == SL_ALLOC_NONE` or `ram_budget_bytes == 0`, and every arena is requested
before use (`runtime/sl_runtime.c`). It never assumes memory.

## 5. Resource-budget requirements (measured, not available)

These are the runtime's own needs, measured on the host and cross-checked on ARM. They say
nothing about whether the camera can supply them.

| Item | Value | Source |
|---|---|---|
| session arena (fixed) | **9,664 B** | `ALIGN8(sizeof(sl_gui_app_t)=4544) + ALIGN8(320*3=960) + ALIGN8(SL_CONFIG_MAX_BYTES=4096) + 64`; asserted in `test_runtime.c` |
| job arena, width `w` | `ALIGN8(jpeg_footprint(w)) + ALIGN8(sizeof(sl_film_t)=272) + ALIGN8(sizeof(sl_profile_t)=140) + ALIGN8(3w) + ALIGN8(SL_RT_PROFILE_MAX+1=2049) + 64`, plus `sl_cr2src_footprint(w)` for RAW | `runtime/sl_runtime.c` `job_start` |
| job at `w=3504` (sensor nominal) | PPM **163,800 B**; CR2 **190,848 B**; peak with session **200,512 B** | formula above; `sl_30d.h` `raw_width` |
| job at `w=3596` (30D CR2 sample width) | PPM **167,856 B**; CR2 **195,456 B**; peak with session **205,120 B** | formula above; width recorded in `runtime/README.md`; `sl_cr2src_footprint(3596) = 27,600` asserted |
| job at `w=8192` (`SL_RT_MAX_DIM`) | PPM **365,384 B**; CR2 **420,560 B**; peak with session **430,224 B** | the largest image the runtime accepts; it refuses the job if the platform cannot grant it |
| static `.bss` outside the arenas | **5,136 B** | `size -t build/arm/libslruntime.a` |
| task stack | worst single frame **920 B**; total depth **unmeasured** | `make arm` stack gate (limit 1024 B/frame); R-16 |
| code | **105,390 B** text, 4 B data | `size -t build/arm/libslruntime.a`, before link-time garbage collection |

> **Superseded 2026-12-01 (consolidation `integration/alpha-architecture-d41c`).** The table
> above predates the planar JPEG band and streaming NR of `9fed738`. The consolidated figures
> at `w=3596` are a 271,304 B PPM job, a 280,968 B peak with the session and **305,496 B for a
> CR2** on host (303,416 B under qemu-arm), pinned by `test_runtime`'s budget boundary and the
> alpha's A7 RAW job. The derivation below is kept as recorded.
>
> **Measured 2026-12-01 (`perf/resource-budget-sl020-023`, `docs/OFFLINE_RESOURCES.md`).** All
> figures re-measured through the real runtime over the SIMULATED platform, including the
> 8192-wide maximum the note above left open: 611,288 B per PPM job, 620,952 B with the
> session. The worst static stack chain is 2,168 B (a lower bound: platform and libc frames
> are excluded), and the product's static state is 5,152 B portable bss plus product state of
> instances. These are requirements to be granted; the absence of any grant in normal
> operation (section 4, R-24/R-28) is unchanged.

So a resident Silver Lantern is a **~205 KiB RAM (200.3 KiB of arenas + 5 KiB static bss) plus
~103 KiB of code** proposition before its stack, using the 3596-sample CR2 width; at the
largest image the runtime accepts it is ~420 KiB of arenas. That is not the 8 KB / 64 KB
figure in older documents. The 64 KiB arena in the emulated adapter
(`SL_30D_EMU_RESERVE_MAX`) cannot hold even one full-width PPM job, which is why the budget
boundary is tested on the simulated platform rather than the adapter.

## 6. Offline validation

### 6.1 The map (ROM facts)

`python3 tools/memory_map_check.py <item1_MAIN_FIRMWARE.bin> runtime/sl_30d_memmap.h`
gives `RESULT: PASS (9/9 facts, 17/17 controls rejected)`. Controls include moving the pool
start, changing the 128 MB default, making the boot `.data` memory-size word non-zero, moving
`.bss`, changing a buffer size or base, moving the heap end, retargeting the allocator
thunks, loosening the free alignment test, retargeting `AllocateMemory`, changing a FileCache
sub-heap size, and three header mutations. Each is rejected by the fact that owns it.

### 6.2 Allocation and release (behaviour)

The adapter's allocator is the only implementation of the grant protocol, so it carries the
behavioural tests (`runtime/test_30d.c`, `test_memory`):

- every live grant is inside the service reserve, 8-byte aligned, non-overlapping with every
  other grant, and `used` equals the sum of live grants — the invariant is re-checked after
  each operation, including 256 mixed allocate/release decisions;
- exactly the reserve can be granted (whole range, in two pieces), 8 more bytes or a ninth
  grant is refused, and the released range is reused;
- double release and release of a pointer the adapter did not grant leave the accounting
  unchanged, as does a refused allocation;
- with no reserve, the adapter reports `0` bytes / `SL_ALLOC_NONE` and refuses every grant.

**A real defect was found and fixed by this validation.** The old free-range search advanced
`off` only past grants that *contained* the candidate start, so a request larger than a hole
was placed across the grant after it — two live arenas aliasing. The churn test reproduced it
with live grants at `[864,1616)` and `[584,1464)` (overlapping on `[864,1464)`), and
`a_arena_init` now re-tests the whole `[off, off+want)` range and moves past every overlapping
grant. The churn invariant is the regression test; the two adapter mutants that reintroduce
the faults ("released grant stays allocated", "live grant not counted") are rejected with 270
and 18 failing checks respectively.

### 6.3 The budget boundary

`runtime/test_runtime.c` `test_budget_boundary` admits a 3596-wide PPM job with exactly
`177,520` bytes of platform budget, asserts `session_bytes == 9664`,
`job_bytes_peak == 167856`, `arena_peak == 177520`, then repeats with `177,519` bytes and
requires `SL_ERR_NOMEM` with no partial file and every byte returned. It also pins
`sl_cr2src_footprint(3596) == 27600`, so the full-width CR2 requirement is
`177,520 + 27,600 = 205,120` B, built from two independently asserted pieces.

Results in this worktree (WSL, `cc` 13.3.0, `arm-none-eabi-gcc` 13.2.1):

```
test_runtime: 234 passed, 0 failed   (224 before this change)
test_30d:     456 passed, 0 failed   (188 before)
controls: 11/11 runtime mutants, 12/12 adapter mutants rejected
make arm: stack gate OK (worst frame 920 B), libc gate OK, libslruntime.a text 105390 bss 5136
```

The genuine-RAW budget path (`test_cr2`) is skipped without `SL_TEST_CR2`; the CR2 share of
the peak is therefore pinned by footprint arithmetic, not by a RAW run in this worktree.

## 7. What is not proven

| Open | Consequence |
|---|---|
| **No grant in normal operation** (no loader) | A resident application cannot obtain memory today; this document establishes what it would have to respect, not that it can run |
| **Canon heap occupancy is unmeasured** | No statement about free bytes is made. The image carries Canon's memory-reporting command names (`memShowLocal`/`memShow` at `0xFFB291FC`/`0xFFB2920C`, `GetMemoryInformation` at `0xFFB29220`), which are the read-only way to measure it later; their callable entry points are not established here |
| **Free asserts** | A single ownership mistake is a camera panic, not an error return; the adapter's record-and-release is the mitigation |
| **The 6 MB heap figure is a range, not capacity** | The heap is subdivided at init and used by 353 call sites; its size says nothing about what is free |
| **Kernel-pool allocation semantics** | VxWorks 5.5.1 semantics are used for what the pool contains; the 30D trace covers the bounds and task stack sizes, not each allocation |
| **Stack depth and code size after `--gc-sections`** | The per-frame gate and archive text are upper-ish bounds, not a linked resident image |
| **`0x800000` and above** | Not attributed for normal operation; the FIR load address is a flasher-context fact |

## 8. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every range comes from instruction decode in the 1.0.6 image on each run; the pool-leftover and "6 MB free" assumptions are explicitly refused. |
| 2 | Identities and addresses traced | **Pass.** Addresses are call sites, literals and function entries, each with a one-word control; the header is checked against the image. |
| 3 | Related-model carry-over labelled | **Pass, labelled.** VxWorks 5.5.1 is the ROM's own version string; the sentence about what the pool holds is VxWorks semantics, marked as such, not a 30D trace. No sibling-body value is used. |
| 4 | Performance estimates measured or labelled | **Pass.** Byte counts are measured (`sizeof`, host run, ARM `size`); the stack total is explicitly unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Read-only image analysis, host and ARM tests; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real ROM bytes, real adapter, real runtime, real platform contract; the emulated platform is labelled, so no tag above `[RE]`/`[SRC]`/`[HOST]`. The churn test found a real bug, which is evidence it is not vacuous. |
| 7 | Evidence tags | **Pass.** `[RE]` `[SRC]` `[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Findings not resolved are logged as R-28 (no granted region / unknown heap occupancy) and
R-24 (no loader context, RAM and stack unmeasured on hardware).

## 9. Reproduce

```sh
cd runtime && make test && make controls && make arm
cd .. && python3 tools/memory_map_check.py \
    artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin runtime/sl_30d_memmap.h
```

The firmware image is a git-ignored local artifact.
