# Offline resource budget — the portable application

> **Integration note (2026-12-01, `integration/accepted-baseline-9c41`).** The tables in
> this document are the record of the resource-budget branch at `f06d11e`. The integrated
> baseline re-ran `tools/resource_report.py` after storage, lifetime, dependency-closure and
> acceptance merged; the regenerated machine report is `docs/OFFLINE_RESOURCE_REPORT.json`,
> and the current headline figures (closure 103,680 B, menu-only 54,029 B, photographic
> 82,951 B, stack chain 2,168 B, static 12,760 B, CR2 peak 305,496 B) are in
> `VERIFICATION.md`, `RISK_REGISTER.md` R-24/R-28 and `PROJECT_STATE.md`.

**Status:** `[SRC]` `[HOST]` `[RE]` only. No camera execution, no deployment, no firmware
change. **Date:** 2026-12-01. **Baseline:** `6728c57`, branch
`perf/resource-budget-sl020-023`, isolated worktree. **Tool:** `tools/resource_report.py`
(+ `tools/resource_probe.c`), results in `docs/OFFLINE_RESOURCE_REPORT.json`.

This document resolves the **offline portions** of SL-020–SL-023. Every physical question
those tickets raise — wall-clock cost, interrupt/task stack headroom, free heap, a granted
memory range — stays open and is listed as such. **No row assumes physical memory is
available.** Each arena below is a requirement the platform must grant; the report says
nothing about whether the 30D can grant it (`docs/MEMORY_ARCHITECTURE.md` §4, R-24, R-28).

## 1. The four tickets

| Issue | Finding | Offline acceptance | Status here |
|---|---|---|---|
| SL-020 | Scheduler costs are placeholders; bounded rows do not establish wall-clock or blocking bounds. | Offline worst-case profiling, realistic asynchronous scheduling, physical timing explicitly unknown. | **Offline part resolved.** Bounded work per step and per job measured; physical timing stated unknown. |
| SL-021 | The 920 B maximum *individual frame* is not a call-chain or interrupt stack bound. | Static chain accounting and stress tests; physical headroom remains unknown. | **Offline part resolved.** Worst static chain 2,160 B; indirect and external edges named; physical headroom unknown. |
| SL-022 | `ecb33d7` fixed overlapping arena grants; verify the fix survives consolidation. | Fragmentation, alignment, overflow, double/foreign release and failure-unwind tests. | **Resolved on this tree** by the allocator suite and its controls (§5). |
| SL-023 | The 8 KiB/64 KiB reserve framing is stale; ARM records kept older numbers. | Separate code, static data, simulator bytes, job peaks and stack; do not assume heap capacity. | **Resolved.** §3–§4 separate product, emulator and harness; no capacity assumed. |

## 2. Method and boundaries

Three independent measurements, each with its own build artefact:

| Measurement | Source of truth | What it can and cannot say |
|---|---|---|
| Code and static memory | ARM objects from `arm_alpha/build` (`arm-none-eabi-gcc` 13.2.1, `-O2 -march=armv5te -marm -mfpu`-free soft-float, `-ffunction-sections -fdata-sections -fstack-usage`) | Per-object `.text`/`.rodata`/`.data`/`.bss`; the linked product closure from `tools/arm_alpha_build.py` is the other end of the same chain. Does not include libc (reported separately by the link gate). |
| Configuration split | A second build of the same sources with `-fno-inline -fno-inline-small-functions -fno-inline-functions-called-once` (`arm_alpha/build-analysis`) | Puts the develop job pipeline in its own functions so a menu-only reachable set exists at all. The *difference* between configurations is the result; absolute analysis sizes are not the production image (production inlines the job loop into `sl_rt_step`, so it has no menu-only boundary to measure). |
| Dynamic arenas | `tools/resource_probe.c` driving the real `sl_runtime` over the SIMULATED platform (`sl_simpf`) | Real grants, real peaks (`rt->session_bytes`, `rt->job_bytes_peak`, simulator peak). The probe recomposes every peak from its parts and fails if that sum drifts; the report also proves the check rejects a 1-byte mutation. |
| Stack chains | `.su` frames + `R_ARM_CALL/JUMP24` edges over the analysis objects | Static worst chain per configuration. Indirect calls through the platform service table and calls into libc/Canon have no static callee, so the total is a **lower bound**; recursion is reported, never silently bounded. |
| Allocator behaviour (SL-022) | `make -C runtime test` and `make -C runtime controls` | Real adapter/runtime binaries over the real service table. Churn, boundary, double/foreign release, failure unwind and their mutants. |

No measurement here reads or writes a camera, card, bootflag or NVRAM. The CR2 fixture used
for the RAW peak is a private 30D file copied to a temporary directory by the probe and
deleted with it; nothing from it is committed.

## 3. Code and static memory, by owner

Production objects (`arm_alpha/build`, `-O2`), before link-time garbage collection:

| Group | text | rodata | code | data | bss | static |
|---|---|---|---|---|---|---|
| Portable product | 101,144 | 21,564 | **122,708** | 4 | 5,148 | **5,152** |
| Emulated platform | 8,912 | 208 | 9,120 | 0 | 0 | 0 |
| Application harness | 9,704 | 4,955 | 14,659 | 4 | 200,032 | 200,036 |

The emulated device state (`g_emu` 142,752 B, `g_cf` 2,780 B, `g_stock` 40 B, `g_co`
2,812 B) is declared in the harness object; the product instances (`g_ad` 4,644 B, `g_pf`
64 B, `g_cx` 1,480 B, `g_rt` 1,320 B) are declared there too. Separated by owner:

| Owner | code (linked, or archive where stated) | static | Note |
|---|---|---|---|
| **Product** | **104,568 B text** (linked closure) / 122,708 B archive code | **5,132 B** bss (closure) + **7,508 B** instances = **12,640 B** | the linked memory attribution gives portable-runtime bss 12,640 B, matching |
| **Emulated platform** | 8,100 B linked text / 9,120 B archive code | **148,384 B** | LCD, stock screen, reserve and CF bodies — simulator state, never shipped |
| **Harness** | 9,737 B linked text / 14,659 B archive code | **44,144 B** | transcript buffers and gate state; never shipped |
| C library in the alpha image | 66,193 B text | 2,672 B | newlib (`rdimon`), not the product's |
| Unattributed linker output | 17,088 B text | 332 B | alignment, veneers, merged read-only data |

The product closure's 104,568 B text is the number the build gate reports; the 122,708 B
archive code is every function in the PORTABLE objects, including the stdio RAW developer
that no product entry point reaches. The emulator adds **~9.1 KB of code** and **148.4 KB of
static state** that a camera build does not carry, and the harness adds 14.7 KB of code and
44.1 KB of static state. Reading the alpha ELF's 194,292 B text or 206,148 B bss as a product
requirement is wrong by exactly those amounts (`arm_alpha/budgets.json` records the same
separation).

Static memory detail that matters for a fit: 5,124 B of the product's 5,152 B is
`engine/src/color.c`'s tables; the policy, runtime, adapter, GUI, file adapter and arbiter
together add **28 B** of `.bss` beyond their instances.

## 4. Configurations

Measured on the analysis build (source function boundaries; `-fno-inline`), 13 entry points
from `runtime/sl_coexist.h`, `runtime/sl_30d.h`, `gui/sl_gui_display.h`:

| Configuration | Code | Functions | Modules | Module static | Worst stack chain |
|---|---|---|---|---|---|
| **Menu-only** (session, menus, keys, display; develop subtree cut at `job_step`, `job_start`, `sl_rt_submit_develop`) | **53,105 B** | 146 | 13 | 5,128 B | **2,160 B** |
| **Photographic** (adds the develop job path) | **82,771 B** | 272 | 20 | 5,140 B | **2,160 B** |
| Control: entry roots with no cut | 82,451 B | — | 20 | — | — |

The cut is the only thing that separates the two: without it the same roots reach 82,451 B.
The menu-only set is session + GUI + config + keys + adapter + colour tables; the develop set
adds JPEG (10,261 B), LJ92 (9,623 B), film (5,712 B), streaming NR (4,764 B), RAW decode
(3,792 B), CR2 source (1,748 B) and metadata (1,415 B) at object granularity.

The photographic configuration's production cost is the 104,568 B linked closure above; the
analysis build's 82,771 B is not the same build and is not comparable in absolute terms. The
useful statement is the same-build split: **the develop pipeline is ~30 KB of source-level
code on top of the ~53 KB menu application.**

**There is no build switch for the menu-only configuration.** Cutting the develop subtree
would need a compile-time or link-time feature boundary in `runtime/sl_runtime.c`; today the
job loop is part of `sl_rt_step` and -O2 inlines it there. The configuration above is a
measurement of what such a build would contain, not a build that exists (recorded as a
finding, not a feature request).

## 5. Dynamic arenas (measured, not assumed)

All figures are grants the platform must make; the runtime refuses to start without a
non-zero reported budget and releases every arena on failure.

| Requirement | Bytes | Measurement |
|---|---|---|
| Session arena (menu-only configuration) | **9,664** | fixed: `ALIGN8(sizeof(sl_gui_app_t)=4544) + ALIGN8(320*3) + ALIGN8(4096) + 64`; measured after `sl_rt_init` |
| PPM job, `w=3504` (sensor nominal) | **264,376** (job arena + film stream) | measured; with session 274,040 |
| PPM job, `w=3596` (30D CR2 sample width) | **271,304** | measured; with session **280,968** |
| PPM job, `w=8192` (`SL_RT_MAX_DIM`) | **611,288** | measured; with session **620,952** — the largest accepted image, previously unmeasured |
| CR2 job, `w=3596`, fixture `IMG_8676` | **295,832** | measured; with session **305,496** |

Parts of the 3596-wide PPM job: JPEG band 100,624 + streaming NR workspace 147,580 (aligned
147,584) + row 10,788 (aligned 10,792) + film struct 272 + profile struct 144 + profile text
520 + arena slack 64, plus the film-stream arena 11,304. Each peak is recomposed from these
parts and compared with the runtime's own counter; a one-byte change to the slack is
rejected by the control.

The 8192-wide requirement was the largest accepted image left unmeasured after `9fed738`
(R-24). It is **611,288 B per job** plus the 9,664 B session, i.e. 620,952 B of arenas — not
a camera fit claim, only a requirement.

## 6. Stack chains (static)

The worst chain is the same in both configurations and is in the GUI draw path, not in
imaging:

```
   8  sl_cx_iterate
  16  cx_iterate
  40  sl_rt_step
  24  sl_gui_render
 896  draw_detail_screen
  24  total_h_sections.constprop.0
 520  section_height.constprop.0
 488  wrap_text_lines.constprop.0
 136  clamp_text.constprop.0
   8  text_width_px.constprop.0
----
2,160 B static worst chain (lower bound)
```

Per entry point: `sl_cx_iterate` 2,160 B; `sl_cx_power_off` 720 B; `sl_30d_shutdown` 120 B;
`sl_30d_init` 48 B; `sl_rt_submit_develop` 32 B; `sl_cx_filter_key`, `sl_cx_init` and
`sl_cx_init_with_display` 24 B; key classification 8 B; `sl_30d_platform` 4 B; the
notification/filter/display-init entries 0 B.

What bounds this number:

- **Indirect calls.** `sl_rt_step` calls the platform through the service table; that edge and
  14 more in menu-only (24 in photographic) have no static callee. The 2,160 B chain crosses
  one such edge, so the real depth is larger by the Canon-side function's frame, which is not
  this product's and is not measured.
- **External leaves.** The chain reaches `memcpy`, `memset`, `snprintf` and `strlen`; their
  frames are libc's and are not counted.
- **Recursion.** None found in the reached product graph; a cycle would be reported and would
  invalidate the numeric bound.
- **Interrupts.** The product has no interrupt handler; SL is called from Canon's contexts.
  An interrupt arriving during a chain adds Canon's ISR stack, which is outside this analysis
  (R-16, R-27).
- **The 920 B figure** reported by `make -C runtime arm` is one frame
  (`draw_detail_screen`), not a chain. The chain is 2,160 B before any platform call.

**Physical headroom remains unknown.** The 4,096 B task stack recorded for Canon's message
task (R-16) is not the stack of an SL task, because no SL task exists yet (R-24). A 2,160 B
static chain is compatible with a 4 KB stack only if Canon's own task stack use plus the
platform callees plus interrupt nesting leave 1,936 B; nothing here measures that.

## 7. Cooperative step bounds (SL-020 offline portion)

| Bound | Value | Source |
|---|---|---|
| Input events per step | 8 | `SL_RT_EVENTS_PER_STEP` |
| Image rows per step | 16 | `SL_RT_ROWS_PER_STEP` |
| Queued jobs | 4 | `SL_RT_QUEUE` |
| Largest accepted side | 8,192 | `SL_RT_MAX_DIM` |
| Steps to finish a 30D-height job (2,336 rows) | ≤ 146 | 2,336 / 16, rounded up |
| One step's worst row batch | 16 rows × width | the job loop, bounded |

The work a step can do is bounded by construction, and the alpha's A4 gate shows a capture
arriving between two rows takes the display and stops SL after the row in flight (R-33:
fail-safe, not atomic). **No wall-clock claim is made**: the camera's step period, the cost
of one row, the scheduler behaviour and the blocking time of the platform calls are unmeasured
(R-27). Host timings are not reported because they would not transfer.

## 8. SL-022: allocator behaviour on the consolidated tree

Re-run in this worktree (WSL, gcc 13.3.0), not inherited from a branch report:

| Suite | Result |
|---|---|
| `make -C runtime test` | `test_runtime` 452, `test_30d` 502, `test_cf` 396, `test_integrated` 1342; `test_input_30d` PASS: 0 failed |
| `make -C runtime controls` | 18/18, 15/15, 26/26, 15/15 mutants rejected |
| Allocator suite (`test_30d` `test_memory` + `test_reserve_alignment`) | churn (256 mixed allocate/release), exact-reserve, one-byte-over, double release, foreign release, no-reserve refusal, alignment and overlap invariants — all passing |
| Budget boundary (`test_runtime` `test_budget_boundary`) | 9,664 + 271,304 admitted exactly; one byte less returns `SL_ERR_NOMEM` with every byte released and no partial file |

The overlapping-grant defect fixed in `ecb33d7` survives the consolidation: the churn
invariant is checked after every operation, and the two adapter mutants that reintroduce the
faults are rejected by 270 and 18 failing checks.

## 9. What this does not establish

| Open | Consequence |
|---|---|
| No granted memory in normal operation | Every arena is a requirement, not an allocation; there is no loader and no measured free heap (R-24, R-28). |
| Canon heap occupancy unmeasured | A 9,664 B session (menus) or a 280,968 B photographic peak may or may not fit; nothing here says it does. |
| No menu-only build | The 53 KB configuration is a reachable-set measurement; the sources have no switch that produces it. |
| Physical stack headroom | The 2,160 B static chain excludes platform callees, libc frames and interrupt nesting; no camera stack is measured. |
| Physical timing | Step period, row cost, blocking time and scheduler costs on a camera are unmeasured (R-27). |
| `--gc-sections` at a camera link | Closure sizes are for this ARM link; a different linker script or ABI adds or removes alignment and veneers. |
| CR2 width coverage | The RAW peak is measured at the sample's 3,596-wide image only; other bodies and widths are not claimed (SL-036: 12-bit 30D files). |

## 10. Reproduce

```sh
# from the repository root, through WSL/Linux
python3 tools/resource_report.py                  # builds production + analysis + probe
python3 tools/resource_report.py --no-build        # reuses the build outputs
SL_TEST_CR2=/path/to/30D.CR2 python3 tools/resource_report.py --json docs/OFFLINE_RESOURCE_REPORT.json

make -C runtime test && make -C runtime controls   # SL-022 behaviour and mutants
python3 tools/arm_alpha_build.py --gate-only       # closure, budgets, stack frame, attribution
```

Toolchain for the recorded numbers: `arm-none-eabi-gcc` 13.2.1 20231009, `cc` 13.3.0
(WSL Ubuntu 24.04), GNU Make 4.3, Python 3.12.3, `qemu-arm` 8.2.2 where used.

## 11. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** No new hardware assumption. The report states what must be granted and never that a grant exists; the 30D width and CR2 sample come from the recorded fixtures and `runtime/README.md`. |
| 2 | Identities, addresses, register meanings traced | **Pass.** No address is used. Code/static bytes are read from the objects and the linked ELF; arena numbers come from the runtime's own counters. |
| 3 | Related-model carry-over labelled | **Pass.** None. The 4,096 B message-task stack is Canon's 30D `[RE]` figure and is used only to say what is *not* proven. |
| 4 | Performance estimates measured or labelled | **Pass.** Byte counts and step bounds are measured; wall-clock, blocking and scheduler costs are explicitly unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Host builds and host execution only; the CR2 fixture is read and copied to a temporary directory; no camera, card, flash or NVRAM access. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real ARM objects, real linked closure, real runtime over the real service table, real allocator suite. The platform below the contract is SIMULATED and labelled; no tag above `[SRC]`/`[HOST]` is claimed. Controls: composition mutation rejected, configuration-cut control, 74/74 runtime mutants. |
| 7 | Evidence tags | **Pass.** `[SRC]` for the tool, `[HOST]` for the results, `[RE]` for the firmware facts referenced. No `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Findings not resolved are recorded as R-24 (no loader, no granted memory, camera stack
unmeasured), R-27 (timing is a model), R-28 (heap occupancy unmeasured) and R-41 (host stdio
in the frozen engine's closure).
