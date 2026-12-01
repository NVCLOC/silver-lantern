# Silver Lantern integrated alpha executable — evidence record

**Status:** `[SRC]` `[HOST]` `[EMU]`. Offline executable for `qemu-arm` user mode and the host.
**Not a firmware image, not a payload, not deployable** (`deployable_firmware: false` in every
record). Architecture and acceptance gates: `docs/EMBEDDED_ARCHITECTURE.md`. Build:
`arm_alpha/` (`arm_alpha/README.md`). Records: `release/arm/v0.1.0-alpha/`.
**Date:** 2026-12-01, branch `integration/alpha-architecture-d41c`.

## 1. What changed and why there is one executable

Before this branch there were three ARM "integrated" executables: `runtime/runtime_demo.elf`
(the runtime over the simulated platform), the `e8c015d` alpha (two stations: the updater-shaped
30D adapter with no policy, then the simulated platform) and the FIR pipeline's use of the
demo. None linked the consolidated coexistence policy, display authority, file adapter, storage
arbiter or streaming NR.

Now there is one: `arm_alpha/sl_alpha.elf` links the product exactly as a camera build would
(policy, runtime, 30D adapter with `sl_fio`/`sl_store`, key decoders, GUI with the display
authority, engine) over the emulator (`sl_30d_emu`, `sl_cf_emu`, the `sl_gui_coexist` Canon
model). The harness calls only the product's entry points. `runtime_demo.c` is removed; the FIR
pipeline's ARM stage builds this executable.

## 2. Build of record

| Item | Value |
|---|---|
| Source commit | the clean commit recorded in `release/arm/v0.1.0-alpha/BUILD_INFO.json`; the ELF hash below is identical from `0f7207e` onward |
| Toolchain | `arm-none-eabi-gcc` 13.2.1 20231009 (newlib `rdimon`), host `gcc` 13.3.0, `qemu-arm` 8.2.2, Python 3.12.3, WSL Ubuntu 24.04 |
| Flags | `-march=armv5te -marm -mfloat-abi=soft -O2 -std=c99 -ffunction-sections -fdata-sections`, `--gc-sections`, `--build-id=none`, `-frandom-seed` per object, `SOURCE_DATE_EPOCH` from git |
| `sl_alpha.elf` | `8edbcfa55c30f0c310ff66695eae4ae9e081c3023e0a2967ed22606a523cdaae`, two independent builds byte-identical |
| Image | text 194,292 B, data 2,024 B, bss 206,148 B (ceilings 196,608 / 4,096 / 360,448) |
| Stack | worst linked frame 920 B (`draw_detail_screen`), limit 1,024 B; not a task-stack bound |
| Artifacts | `ALPHA_CHART.JPG` `bc7a4af2…35b51ba8`, `ALPHA_30D_LCD.PPM` `ae54b828…7fae3c71` (full hashes in `SHA256SUMS`); ARM == host byte for byte |

**Accepted-harness reconciliation (2026-12-01).** The accepted concurrency correction
(`37021bd`, SL-015..SL-018) changed two policy semantics that the pre-existing alpha and
acceptance harnesses had not adopted:

1. a session-open fault leaves the raw `state` at FOREGROUND while the public
   `sl_cx_state()` reports BACKGROUND (the authority already names Canon); the harnesses now
   assert the public view, not the stale internal field;
2. a power-off that preempts `sl_rt_step` releases the session and returns **-1 from the
   same `sl_cx_iterate`**, not from the next one; the harnesses now assert that accepted
   contract.

The behavioural mutation seams in `arm_alpha/controls_accept.sh` and
`tools/arm_alpha_build.py` were retargeted to the consolidated policy (`cx_foreground`, the
deferred `cx_release` and the power-off owner write) because their old source patterns no
longer existed. No product source and no freestanding source changed.

| Run after reconciliation | Result |
|---|---|
| `make -C arm_alpha check` | 82 checks, 0 failures, ARM == host; `ALPHA_CHART.JPG` `bc7a4af2…`, `ALPHA_30D_LCD.PPM` `ae54b828…` (the recorded artifacts) |
| `make -C arm_alpha controls` | 19/19 rejected |
| `make -C arm_alpha gate` | gate result OK |
| `make -C arm_alpha accept-check` | 172 checks, 0 failures, ARM == host |
| `make -C arm_alpha accept-controls` | 12/12 rejected |

The alpha ELF hash recorded in `docs/ARM_ALPHA.md` §2 is the `6728c57` build; rebuilding from
this branch's harness source gives a different ELF hash because the harness object is part of
the image, while the generated photographic and LCD artifacts remain the recorded hashes.

Reproduce from a clean checkout (WSL/Linux):

```
python3 tools/arm_alpha_build.py --require-clean
make -C arm_alpha controls
make -C arm_alpha check CR2=<path to a 30D .CR2>     # optional RAW job
```

## 3. Memory split (linked symbols, loadable sections)

| Group | text | data | bss |
|---|---:|---:|---:|
| product (PORTABLE + product instances) | 92,286 | 0 | 12,640 |
| emulated platform (+ `g_emu` 142,752, `g_cf`, `g_stock`, `g_co`) | 8,100 | 0 | 148,384 |
| application harness | 9,737 | 4 | 44,140 |
| C library | 66,153 | 1,720 | 952 |
| unattributed (alignment, veneers, merged rodata) | 17,088 | 300 | 32 |

The groups plus the residual equal the section totals (gated). Emulated device state is
simulator memory and never ships. **Product closure** (PORTABLE objects alone from the product
entry points, no library): 103,680 B text, 0 B data, 5,132 B bss, with the external symbols in
`docs/EMBEDDED_ARCHITECTURE.md` §4 (compiler runtime, libc memory/string and format, libm `pow`;
no host stdio or allocator, R-41). Measured job arenas (A7 RAW job, IMG_9955): 303,416 B
under qemu-arm, 305,496 B on host, inside a SIMULATED 512 KB reserve. None of these is a camera
fit claim (R-24, R-28).

## 4. Results

| Run | Result |
|---|---|
| `make -C arm_alpha check` | ARM (qemu-arm) and host: 82 checks, 0 failures each; artifacts identical |
| `make -C arm_alpha check CR2=IMG_9955.CR2` | 89 checks, 0 failures each; `ALPHA_RAW.JPG` identical |
| `tools/arm_alpha_build.py --require-clean` | all ELF, budget, stack, memory, inventory, freeze, service, persistence, core-dependency and product-closure gates pass; two identical emulated runs; ARM == host |
| `make -C arm_alpha controls` | 19/19 rejected: text budget, stack, static link, reproducibility, memory split, freeze, inventory, persistence, core dependency, closure-emulator, closure-libc, closure-host-stdio, closure-without-profile, service boundary, and behavioural mutants of the storage gate (A1), display gate (A4), power-off display (A6), session-lifetime owner (A6, crashes), Canon's INFO key (A2/A3) |

## 5. What this is not

It runs over SIMULATED services. It is no evidence that a 30D provides a draw callback, a key
filter hook, a memory reserve, capture or power-off notifications, or a loader
(`docs/EMBEDDED_ARCHITECTURE.md` §5). Semihosting exists only in this image. The FIR release
stays withheld (R-40).

## 6. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new hardware assumption; every service is emulated and listed as unavailable. |
| 2 | Identities and addresses traced | **Pass.** No address added; the RE checks re-derive the existing facts. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** Sizes and arenas are measured on this image; no timing claim. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real product code end to end; the platform and Canon's side are labelled emulations; behavioural controls prove the gates fail without the behaviour. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only. |

## 7. Independent acceptance suite (SL-024, SL-025)

`arm_alpha/accept_minimal.c` is a second executable over the same PORTABLE and EMULATED
objects. It shares no helper or expected value with `sl_alpha.c`: it has its own MainCtrl
driver, stock-event accounting and LCD oracle (each packed nibble is checked against the
nearest live palette entry for the frame the runtime says it is showing). It changes no
product source and is not linked into `sl_alpha.elf`.

| Run | Result |
|---|---|
| `make -C arm_alpha accept` | 172 checks, 0 failures (host): INIT 18, MENU 39, STOCK 35, CAPS 39, MEMORY 19, SHUTDOWN 22 |
| `make -C arm_alpha accept-check` | host and qemu-arm transcripts identical |
| `make -C arm_alpha accept-controls` | 12/12 behavioural mutants rejected, each in its named area |

The suite accepts initialisation, normal-context menu entry/exit with the expected palette,
preservation of Canon's control events, capability-gated features (storage withheld, Live
View/Fusion disabled with a reason, no invented physical control), insufficient-memory
refusal and orderly shutdown. Residuals: R-48 (GUI capability flags remain product-local),
R-49 (the integrated exit is the entry hook's gesture, not a physical key). Results and the
self-review are in `VERIFICATION.md`, "Minimal-alpha acceptance suite".
